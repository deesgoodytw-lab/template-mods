#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include <Geode/Geode.hpp>
#include <Geode/modify/CCHttpClient.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/GJGarageLayer.hpp>
#include <Geode/modify/GameManager.hpp>
#include <Geode/modify/GameStatsManager.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/file.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace geode::prelude;

struct GifCfg {
    int w = 96, f = 0;
    float spd = 1.0f;
    bool unl = false, fit = true, solidAll = false;
    std::set<int> solidKeys;
};

struct SkinFrame {
    CCTexture2D* tex = nullptr;
    float delay = 0.12f;
};

struct AnimAsset {
    std::vector<SkinFrame> frames;
    int idx = 0;
    float timer = 0.0f;
    unsigned int lastTickFrame = 0;

    void clear() {
        for (auto& sf : frames) {
            if (sf.tex) sf.tex->release();
        }
        frames.clear();
        idx = 0;
        timer = 0.0f;
    }

    void tick(float dt) {
        if (frames.size() <= 1) return;
        unsigned int curFrame = CCDirector::sharedDirector()->getTotalFrames();
        if (curFrame == lastTickFrame) return;
        lastTickFrame = curFrame;

        timer += std::min(dt, 0.1f);
        float curDelay = frames[idx % frames.size()].delay;
        if (timer >= curDelay) {
            timer -= curDelay;
            if (timer > curDelay) timer = 0.0f;
            idx = (idx + 1) % (int)frames.size();
        }
    }

    CCTexture2D* currentTex() const {
        if (frames.empty()) return nullptr;
        return frames[idx % (int)frames.size()].tex;
    }
};

static AnimAsset s_modeSkins[8];
static AnimAsset s_trailSkin;

static int getPlayerModeIndex(PlayerObject* p) {
    if (!p) return 0;
    if (p->m_isShip) return 1;
    if (p->m_isBall) return 2;
    if (p->m_isBird) return 3;
    if (p->m_isDart) return 4;
    if (p->m_isRobot) return 5;
    if (p->m_isSpider) return 6;
    if (p->m_isSwing) return 7;
    return 0;
}

static int iconTypeToModeIndex(IconType t) {
    switch (t) {
        case IconType::Ship: return 1;
        case IconType::Ball: return 2;
        case IconType::Ufo: return 3;
        case IconType::Wave: return 4;
        case IconType::Robot: return 5;
        case IconType::Spider: return 6;
        case IconType::Swing: return 7;
        default: return 0;
    }
}

static std::string getCustomServerUrl() {
    std::string url = Mod::get()->getSavedValue<std::string>("gdps_url", "");
    while (!url.empty() && (url.back() == ' ' || url.back() == '/')) url.pop_back();
    return url;
}

static int getLootMult() {
    int64_t val = Mod::get()->getSavedValue<int64_t>("loot_mult", 1);
    return (int)std::clamp<int64_t>(val, 1, 1000000);
}

static bool isUnlockIconsOn() {
    return Mod::get()->getSavedValue<bool>("unlock_icons", false);
}

static float getSkinScale() {
    return std::clamp((float)Mod::get()->getSavedValue<double>("skin_scale", 1.0), 0.2f, 5.0f);
}

static bool isLeaderboardKey(const std::string& k) {
    return (
        k == "4" || k == "5" || k == "6" || k == "8" ||
        k == "12" || k == "28" || k == "29" || k == "40"
    );
}

static bool isSafeCurrencyKey(const std::string& k) {
    if (isLeaderboardKey(k)) return false;
    return (
        k == "1" || k == "2" || k == "13" || k == "14" || k == "21" ||
        k == "16" || k == "17" || k == "18" || k == "19" || k == "20" ||
        k == "23" || k == "24" || k == "25" || k == "26" || k == "27"
    );
}
static bool decodeGifIntoAsset(const asp::fs::Path& path, AnimAsset& target) {
    std::ifstream f(path.native(), std::ios::binary | std::ios::ate);
    if (!f.is_open()) return false;
    std::vector<unsigned char> buf(f.tellg());
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(buf.data()), buf.size())) return false;

    int* dly = nullptr;
    int w = 0, h = 0, n = 0, c = 0;
    unsigned char* data = stbi_load_gif_from_memory(buf.data(), (int)buf.size(), &dly, &w, &h, &n, &c, 4);
    if (!data) { data = stbi_load_from_memory(buf.data(), (int)buf.size(), &w, &h, &c, 4); n = 1; }
    if (!data || w <= 0 || h <= 0) return false;

    target.clear();
    size_t stride = (size_t)w * h * 4;
    for (int i = 0; i < n; ++i) {
        auto* tex = new CCTexture2D();
        if (tex->initWithData(data + (i * stride), kCCTexture2DPixelFormat_RGBA8888, w, h, CCSize{ (float)w, (float)h })) {
            tex->setAntiAliasTexParameters();
            SkinFrame sf;
            sf.tex = tex;
            float rawSec = 0.12f;
            if (dly && dly[i] > 0) {
                rawSec = (dly[i] > 15) ? (dly[i] / 1000.0f) : (dly[i] / 100.0f);
            }
            sf.delay = std::clamp(rawSec, 0.05f, 2.0f);
            target.frames.push_back(sf);
        } else {
            delete tex;
        }
    }
    if (dly) stbi_image_free(dly);
    stbi_image_free(data);
    return !target.frames.empty();
}

static void pickModeSkin(int modeIdx, bool applyAll) {
    utils::file::FilePickOptions opts;
    async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [modeIdx, applyAll](auto res) {
        if (res.isOk()) if (auto opt = res.unwrap()) {
            if (applyAll) {
                bool okAny = false;
                for (int i = 0; i < 8; ++i) {
                    if (decodeGifIntoAsset(opt.value(), s_modeSkins[i])) okAny = true;
                }
                if (okAny) Notification::create("Applied Skin to ALL Modes!", NotificationIcon::Success)->show();
                else Notification::create("Could not load image or GIF.", NotificationIcon::Error)->show();
            } else {
                int m = std::clamp(modeIdx, 0, 7);
                if (decodeGifIntoAsset(opt.value(), s_modeSkins[m])) {
                    Notification::create("Mode Skin Applied!", NotificationIcon::Success)->show();
                } else {
                    Notification::create("Could not load image or GIF.", NotificationIcon::Error)->show();
                }
            }
        }
    });
}

static void pickTrailGif() {
    utils::file::FilePickOptions opts;
    async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [](auto res) {
        if (res.isOk()) if (auto opt = res.unwrap()) {
            if (decodeGifIntoAsset(opt.value(), s_trailSkin)) {
                Notification::create("Custom GIF Trail Applied!", NotificationIcon::Success)->show();
            } else {
                Notification::create("Could not load trail GIF.", NotificationIcon::Error)->show();
            }
        }
    });
}

static void clearAllCustomSkins() {
    for (int i = 0; i < 8; ++i) s_modeSkins[i].clear();
}

static int quantKey(unsigned char r, unsigned char g, unsigned char b) {
    int qr = (r / 12) * 12, qg = (g / 12) * 12, qb = (b / 12) * 12;
    return (qr << 16) | (qg << 8) | qb;
}

static bool sameCol(const unsigned char* a, const unsigned char* b) {
    return std::abs((int)a[0] - b[0]) <= 14 && std::abs((int)a[1] - b[1]) <= 14 && std::abs((int)a[2] - b[2]) <= 14;
}

static int getChan(unsigned char r, unsigned char g, unsigned char b, std::map<int, int>& pal, int& nc, std::string& ts) {
    int k = quantKey(r, g, b);
    int qr = (k >> 16) & 255, qg = (k >> 8) & 255, qb = k & 255;
    auto it = pal.find(k);
    if (it != pal.end()) return it->second;
    if (nc <= 940) {
        int ch = nc++;
        pal[k] = ch;
        ts += fmt::format("1,899,2,0,3,{},7,{},8,{},9,{},10,0,23,{};", 300 + (ch % 300), qr, qg, qb, ch);
        return ch;
    }
    int bestCh = 10, bestDist = 99999999;
    for (auto const& [pk, pch] : pal) {
        int pr = (pk >> 16) & 255, pg = (pk >> 8) & 255, pb = pk & 255;
        int dist = (qr - pr) * (qr - pr) + (qg - pg) * (qg - pg) + (qb - pb) * (qb - pb);
        if (dist < bestDist) { bestDist = dist; bestCh = pch; }
    }
    pal[k] = bestCh;
    return bestCh;
}

static bool isKeySolid(int k, const GifCfg& cfg) {
    if (cfg.solidAll) return true;
    if (cfg.solidKeys.empty()) return false;
    int r = (k >> 16) & 255, g = (k >> 8) & 255, b = k & 255;
    for (int sk : cfg.solidKeys) {
        int sr = (sk >> 16) & 255, sg = (sk >> 8) & 255, sb = sk & 255;
        if (std::abs(r - sr) + std::abs(g - sg) + std::abs(b - sb) <= 72) return true;
    }
    return false;
}
static void importGif(LevelEditorLayer* ed, const asp::fs::Path& path, const GifCfg& cfg) {
    if (!ed) return;
    std::ifstream f(path.native(), std::ios::binary | std::ios::ate);
    if (!f.is_open()) return;
    std::vector<unsigned char> buf(f.tellg());
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(buf.data()), buf.size())) return;

    int* dly = nullptr;
    int w = 0, h = 0, n = 0, c = 0;
    unsigned char* data = stbi_load_gif_from_memory(buf.data(), (int)buf.size(), &dly, &w, &h, &n, &c, 4);
    if (!data) { data = stbi_load_from_memory(buf.data(), (int)buf.size(), &w, &h, &c, 4); n = 1; }
    if (!data || w <= 0 || h <= 0) return;

    int outW = cfg.fit ? (cfg.unl ? 150 : 96) : std::clamp(cfg.w, 8, cfg.unl ? 400 : 140);
    int outH = std::max(1, (int)std::round((float)h * ((float)outW / w)));
    int totF = (cfg.unl || cfg.f <= 0) ? n : std::min(n, cfg.f);

    float bs = std::clamp(22.0f / (float)outW, 0.06f, 0.5f);
    float st = 29.5f * bs;
    float s9 = bs * 4.0f;
    size_t stride = (size_t)w * h * 4;
    int nc = 10;
    std::map<int, int> pal;
    std::string lvl = "1,1007,2,0,3,240,51,996,10,0;";
    std::vector<unsigned char> row(outW * 4);

    for (int i = 0; i < totF; ++i) {
        int fg = 100 + i;
        const unsigned char* ptr = data + (i * stride);
        float rawSec = 0.12f;
        if (dly && dly[i] > 0) {
            rawSec = (dly[i] > 15) ? (dly[i] / 1000.0f) : (dly[i] / 100.0f);
        }
        float delay = std::clamp(rawSec / std::max(0.1f, cfg.spd), 0.04f, 2.5f);

        for (int y = 0; y < outH; ++y) {
            int y0 = (y * h) / outH, y1 = std::max(y0 + 1, ((y + 1) * h) / outH);
            for (int x = 0; x < outW; ++x) {
                int x0 = (x * w) / outW, x1 = std::max(x0 + 1, ((x + 1) * w) / outW);
                int sr = 0, sg = 0, sb = 0, sa = 0, cnt = 0;
                for (int py = y0; py < y1; ++py) {
                    for (int px = x0; px < x1; ++px) {
                        size_t idx = ((size_t)py * w + px) * 4;
                        sr += ptr[idx]; sg += ptr[idx + 1]; sb += ptr[idx + 2]; sa += ptr[idx + 3];
                        ++cnt;
                    }
                }
                row[x * 4] = cnt ? sr / cnt : 0;
                row[x * 4 + 1] = cnt ? sg / cnt : 0;
                row[x * 4 + 2] = cnt ? sb / cnt : 0;
                row[x * 4 + 3] = cnt ? sa / cnt : 0;
            }
            for (int x = 0; x < outW; ) {
                if (row[x * 4 + 3] < 100) { ++x; continue; }
                int run = 1;
                while (x + run < outW && row[(x + run) * 4 + 3] >= 100 && sameCol(&row[x * 4], &row[(x + run) * 4])) ++run;
                unsigned char r = row[x * 4], g = row[x * 4 + 1], b = row[x * 4 + 2];
                int ch = getChan(r, g, b, pal, nc, lvl);
                float bx = 210.0f + (x + (run - 1) * 0.5f) * st;
                float by = 135.0f + (outH - 1 - y) * st;
                std::string grpStr = (totF > 1) ? fmt::format(",57,{}", fg) : "";
                lvl += fmt::format("1,917,2,{:.2f},3,{:.2f},21,{},22,{},128,{:.3f},129,{:.3f}{};", bx, by, ch, ch, s9 * run * 1.03f, s9 * 1.04f, grpStr);

                if (isKeySolid(quantKey(r, g, b), cfg)) {
                    std::string hitGrp = (totF > 1) ? fmt::format(",57,{}.996", fg) : ",57,996";
                    lvl += fmt::format("1,1,2,{:.2f},3,{:.2f},128,{:.3f},129,{:.3f}{};", bx, by, bs * run, bs, hitGrp);
                }
                x += run;
            }
        }
        if (totF > 1) {
            int sg = 300 + i, pf = 100 + (i == 0 ? totF - 1 : i - 1), ns = 300 + ((i + 1) % totF);
            float cx = 120.0f + i * 20.0f;
            if (i > 0) lvl += fmt::format("1,1049,2,30,3,{},51,{},56,0;", 300 + i * 12, fg);
            lvl += fmt::format(
                "1,1049,2,{:.1f},3,390,51,{},56,0,57,{},62,1,87,1;"
                "1,1049,2,{:.1f},3,360,51,{},56,1,57,{},62,1,87,1;"
                "1,1268,2,{:.1f},3,420,51,{},63,{:.3f},57,{},62,1,87,1;",
                cx - 1.0f, pf, sg, cx + 1.0f, fg, sg, cx + 2.0f, ns, delay, sg
            );
        }
    }
    if (totF > 1) lvl += "1,1268,2,60,3,360,51,300,63,0;";
    if (dly) stbi_image_free(dly);
    stbi_image_free(data);

    ed->createObjectsFromString(lvl, true, true);
    ed->updateOptions();
    Notification::create(fmt::format("Built {}x{} ({} frames)!", outW, outH, totF), NotificationIcon::Success)->show();
}

struct GdpsHttpHook : Modify<GdpsHttpHook, CCHttpClient> {
    void send(CCHttpRequest* req) {
        std::string custom = getCustomServerUrl();
        if (!custom.empty() && req) {
            if (custom.find("://") == std::string::npos) {
                custom = "https://" + custom;
            }
            std::string url = req->getUrl();
            std::string host = std::string("boomlings") + ".com";
            std::string wwwHost = std::string("www.") + host;
            std::string dbPath = "/database";
            std::string targets[4] = {
                std::string("https://") + wwwHost + dbPath,
                std::string("http://") + wwwHost + dbPath,
                std::string("https://") + host + dbPath,
                std::string("http://") + host + dbPath
            };
            for (const auto& prefix : targets) {
                if (url.rfind(prefix, 0) == 0) {
                    url.replace(0, prefix.size(), custom);
                    req->setUrl(url.c_str());
                    break;
                }
            }
        }
        CCHttpClient::send(req);
    }
};
struct BeatPoint {
    float timeSec = 0.0f;
    float energy = 0.5f;
    bool isDrop = false;
};

static std::vector<BeatPoint> analyzeSongBeats(LevelEditorLayer* ed, int totalBeatsFallback) {
    std::vector<BeatPoint> beats;
    std::string audioFile;
    if (ed && ed->m_levelSettings) {
        audioFile = ed->m_levelSettings->getAudioFileName();
    }
    std::vector<unsigned char> raw;
    if (!audioFile.empty()) {
        std::string fullPath = CCFileUtils::sharedFileUtils()->fullPathForFilename(audioFile.c_str(), false);
        std::ifstream f(fullPath, std::ios::binary | std::ios::ate);
        if (f.is_open()) {
            size_t sz = (size_t)f.tellg();
            size_t cap = std::min<size_t>(sz, 10 * 1024 * 1024);
            raw.resize(cap);
            f.seekg(0, std::ios::beg);
            f.read(reinterpret_cast<char*>(raw.data()), cap);
        }
    }

    int count = std::clamp(totalBeatsFallback, 80, 260);
    if (raw.size() > 8192) {
        size_t chunk = raw.size() / count;
        std::vector<float> vals(count, 0.0f);
        float maxV = 0.001f;
        for (int i = 0; i < count; ++i) {
            size_t start = i * chunk;
            size_t end = std::min(raw.size(), start + chunk);
            double acc = 0.0;
            size_t step = std::max<size_t>(1, (end - start) / 320);
            int samples = 0;
            for (size_t j = start + step; j < end; j += step) {
                int diff = std::abs((int)raw[j] - (int)raw[j - step]);
                acc += diff;
                ++samples;
            }
            vals[i] = samples ? (float)(acc / samples) : 0.5f;
            maxV = std::max(maxV, vals[i]);
        }
        for (int i = 0; i < count; ++i) {
            float norm = vals[i] / maxV;
            float prev = (i > 0) ? (vals[i - 1] / maxV) : norm;
            bool drop = (norm > 0.65f) && (norm - prev > 0.12f || norm > 0.80f);
            beats.push_back({ i * 0.42f, norm, drop });
        }
    } else {
        for (int i = 0; i < count; ++i) {
            float phase = (float)(i % 32) / 32.0f;
            bool drop = (i >= 24 && ((i % 32) < 16));
            float energy = drop ? 0.92f : (0.35f + 0.45f * phase);
            beats.push_back({ i * 0.42f, energy, drop });
        }
    }
    return beats;
}

static void generateAutoLevel(LevelEditorLayer* ed, int diffTier) {
    if (!ed) return;
    auto beats = analyzeSongBeats(ed, 130 + diffTier * 10);
    std::mt19937 rng(2026 + diffTier * 131);

    int palettes[5][4][3] = {
        { { 12, 22, 58 }, { 30, 185, 255 }, { 160, 248, 255 }, { 255, 70, 175 } },   // Cyber Cyan
        { { 42, 10, 58 }, { 225, 45, 205 }, { 255, 165, 245 }, { 70, 235, 255 } },   // Neon Synth
        { { 56, 8, 12 },  { 255, 36, 36 },  { 255, 185, 85 },  { 255, 240, 180 } },  // Crimson Hell
        { { 10, 44, 30 }, { 30, 235, 130 }, { 190, 255, 215 }, { 255, 215, 65 } },   // Emerald Core
        { { 28, 18, 56 }, { 255, 180, 30 }, { 255, 245, 170 }, { 160, 95, 255 } }    // Royal Astral
    };
    int pIdx = (diffTier >= 7) ? 2 : (diffTier % 5);
    auto& pal = palettes[pIdx];

    std::string lvl;
    lvl += fmt::format("1,899,2,0,3,300,7,{},8,{},9,{},10,0,23,1000;", pal[0][0], pal[0][1], pal[0][2]);
    lvl += fmt::format("1,899,2,0,3,330,7,{},8,{},9,{},10,0,23,1001;", pal[0][0] / 2, pal[0][1] / 2, pal[0][2] / 2);
    lvl += fmt::format("1,899,2,0,3,360,7,{},8,{},9,{},10,0,23,10;", pal[1][0], pal[1][1], pal[1][2]);
    lvl += fmt::format("1,899,2,0,3,390,7,{},8,{},9,{},10,0,23,11;", pal[2][0], pal[2][1], pal[2][2]);
    lvl += fmt::format("1,899,2,0,3,420,7,{},8,{},9,{},10,0,23,12;", pal[3][0], pal[3][1], pal[3][2]);

    int startSpeedObj = (diffTier <= 1) ? 200 : (diffTier <= 4 ? 201 : (diffTier <= 7 ? 202 : 203));
    float speedX = (diffTier <= 1) ? 251.0f : (diffTier <= 4 ? 311.0f : (diffTier <= 7 ? 387.0f : 468.0f));
    lvl += fmt::format("1,{},2,165,3,75;", startSpeedObj);

    int curMode = 0; // 0=Cube, 1=Ship, 2=Ball, 3=UFO, 4=Wave
    int modePortals[5] = { 12, 13, 47, 111, 660 };
    float curY = 45.0f;

    for (size_t i = 0; i < beats.size(); ++i) {
        const auto& b = beats[i];
        float x = 285.0f + b.timeSec * speedX;

        // Beat-synced Pulse (1006) & Drop Camera Shake (1520)
        if (b.isDrop || (i % 2 == 0)) {
            int targetCh = b.isDrop ? 1000 : 11;
            int r = b.isDrop ? pal[2][0] : pal[1][0];
            int g = b.isDrop ? pal[2][1] : pal[1][1];
            int bl = b.isDrop ? pal[2][2] : pal[1][2];
            lvl += fmt::format("1,1006,2,{:.1f},3,450,7,{},8,{},9,{},45,0.03,46,0.04,47,0.18,51,{};", x, r, g, bl, targetCh);
            if (b.isDrop && diffTier >= 4 && (i % 4 == 0)) {
                lvl += fmt::format("1,1520,2,{:.1f},3,480,75,1.8,84,0.14;", x);
            }
        }

        // Switch gamemode on major beat drops
        if (b.isDrop && i > 8 && (i % 14 == 0)) {
            int maxModes = (diffTier <= 2) ? 3 : 5;
            curMode = (curMode + 1) % maxModes;
            curY = (curMode == 1 || curMode == 3 || curMode == 4) ? 150.0f : 45.0f;
            lvl += fmt::format("1,{},2,{:.1f},3,{:.1f};", modePortals[curMode], x - 15.0f, curY + 30.0f);
            if (diffTier >= 5) {
                lvl += fmt::format("1,203,2,{:.1f},3,{:.1f};", x + 15.0f, curY + 60.0f);
            }
        }

        // Ambient floating background deco pillars
        if (i % 3 == 0) {
            float bgY = 255.0f + (float)((i % 3) * 30.0f);
            lvl += fmt::format("1,211,2,{:.1f},3,{:.1f},21,12,22,12,128,1.5,129,2.2;", x, bgY);
        }

        if (curMode == 0 || curMode == 2) {
            int stepChoice = (int)(rng() % 3);
            if (b.isDrop && diffTier >= 2) {
                curY = std::clamp(curY + (stepChoice == 0 ? 30.0f : (stepChoice == 1 ? -30.0f : 0.0f)), 45.0f, 165.0f);
            } else if (i % 4 == 0) {
                curY = 45.0f;
            }

            // 4-block wide decorated neon structure with inner glow core + base pillar
            for (int bxOff = -1; bxOff <= 2; ++bxOff) {
                float bx = x + bxOff * 30.0f;
                lvl += fmt::format("1,1,2,{:.1f},3,{:.1f},21,10,22,11;", bx, curY);
                lvl += fmt::format("1,211,2,{:.1f},3,{:.1f},21,11,22,12,128,0.78,129,0.78;", bx, curY);
                for (float py = curY - 30.0f; py >= 15.0f; py -= 30.0f) {
                    lvl += fmt::format("1,1,2,{:.1f},3,{:.1f},21,10,22,10;", bx, py);
                }
            }

            // Synced Click Gameplay on Beat
            if (b.isDrop || (i % (diffTier >= 5 ? 1 : 2) == 0)) {
                if (curMode == 2) {
                    int orbId = (diffTier >= 5 && b.isDrop) ? 84 : 36;
                    lvl += fmt::format("1,{},2,{:.1f},3,{:.1f};", orbId, x + 45.0f, curY + 45.0f);
                } else if (b.isDrop && diffTier >= 4) {
                    int orbId = (diffTier >= 7 && (i % 3 == 0)) ? 1330 : (diffTier >= 6 ? 141 : 36);
                    lvl += fmt::format("1,8,2,{:.1f},3,{:.1f},21,12;", x + 15.0f, curY + 30.0f);
                    if (diffTier >= 6) {
                        lvl += fmt::format("1,8,2,{:.1f},3,{:.1f},21,12;", x + 45.0f, curY + 30.0f);
                    }
                    lvl += fmt::format("1,{},2,{:.1f},3,{:.1f};", orbId, x + 30.0f, curY + 75.0f);
                } else {
                    lvl += fmt::format("1,8,2,{:.1f},3,{:.1f},21,12;", x + 15.0f, curY + 30.0f);
                    if (diffTier >= 5) {
                        lvl += fmt::format("1,8,2,{:.1f},3,{:.1f},21,12;", x + 45.0f, curY + 30.0f);
                    }
                }
            }

            lvl += fmt::format("1,1705,2,{:.1f},3,{:.1f},21,12,128,0.85,129,0.85;", x + 15.0f, curY + 175.0f);
        } else {
            // Ship / UFO / Wave corridor with pulsing neon borders
            float gap = std::max(90.0f, 195.0f - diffTier * 10.5f);
            float waveOffset = std::sin((float)i * 0.72f) * (b.isDrop ? 62.0f : 32.0f);
            float center = std::clamp(155.0f + waveOffset, 95.0f, 230.0f);
            float botY = center - gap * 0.5f;
            float topY = center + gap * 0.5f;

            lvl += fmt::format("1,1,2,{:.1f},3,{:.1f},21,10,22,11;", x, botY);
            lvl += fmt::format("1,211,2,{:.1f},3,{:.1f},21,11,22,12,128,0.8,129,0.8;", x, botY);
            lvl += fmt::format("1,1,2,{:.1f},3,{:.1f},21,10,22,11;", x, topY);
            lvl += fmt::format("1,211,2,{:.1f},3,{:.1f},21,11,22,12,128,0.8,129,0.8;", x, topY);

            if (b.isDrop && diffTier >= 4 && (i % 3 == 0)) {
                lvl += fmt::format("1,1705,2,{:.1f},3,{:.1f},21,12,128,0.62,129,0.62;", x + 15.0f, center);
            }
        }
    }

    ed->createObjectsFromString(lvl, true, true);
    ed->updateOptions();
    const char* diffNames[10] = {
        "Easy", "Normal", "Hard", "Harder", "Insane",
        "Easy Demon", "Medium Demon", "Hard Demon", "Insane Demon", "Extreme Demon"
    };
    Notification::create(fmt::format("Built {} ({} Beat Events)!", diffNames[std::clamp(diffTier, 0, 9)], beats.size()), NotificationIcon::Success)->show();
}
struct SafeStatMultiplierHook : Modify<SafeStatMultiplierHook, GameStatsManager> {
    void incrementStat(const char* key, int amount) {
        int mult = getLootMult();
        if (mult > 1 && amount > 0 && key) {
            std::string k(key);
            if (isSafeCurrencyKey(k)) {
                long long scaled = (long long)amount * (long long)mult;
                amount = (int)std::min<long long>(scaled, 1000000000LL);
            }
        }
        GameStatsManager::incrementStat(key, amount);
    }

    bool isItemUnlocked(UnlockType type, int id) {
        if (isUnlockIconsOn()) return true;
        return GameStatsManager::isItemUnlocked(type, id);
    }
};

struct AllCurrencyLevelHook : Modify<AllCurrencyLevelHook, PlayLayer> {
    struct Fields {
        bool rewarded = false;
    };

    void resetLevel() {
        m_fields->rewarded = false;
        PlayLayer::resetLevel();
    }

    void levelComplete() {
        PlayLayer::levelComplete();
        int mult = getLootMult();
        if (mult > 1 && !m_isPracticeMode && !m_fields->rewarded) {
            m_fields->rewarded = true;
            auto* gsm = GameStatsManager::sharedState();
            if (gsm) {
                gsm->incrementStat("14", 25);
                gsm->incrementStat("13", 5);
                gsm->incrementStat("21", 1);
                const char* shards[10] = { "16", "17", "18", "19", "20", "23", "24", "25", "26", "27" };
                for (const char* s : shards) {
                    gsm->incrementStat(s, 1);
                }
            }
        }
    }
};

struct OptionalIconUnlockHook : Modify<OptionalIconUnlockHook, GameManager> {
    bool isIconUnlocked(int id, IconType type) {
        if (isUnlockIconsOn()) return true;
        return GameManager::isIconUnlocked(id, type);
    }
    bool isColorUnlocked(int id, UnlockType type) {
        if (isUnlockIconsOn()) return true;
        return GameManager::isColorUnlocked(id, type);
    }
};

struct CustomPlayerSkinHook : Modify<CustomPlayerSkinHook, PlayerObject> {
    struct Fields {
        CCSprite* skinSprite = nullptr;
        CCTexture2D* lastTex = nullptr;
        float trailSpawnTimer = 0.0f;
    };

    void setDefaultPartsVisible(bool vis) {
        if (m_iconSprite) m_iconSprite->setVisible(vis);
        if (m_iconSpriteSecondary) m_iconSpriteSecondary->setVisible(vis);
        if (m_iconGlow) m_iconGlow->setVisible(vis);
        if (m_vehicleSprite) m_vehicleSprite->setVisible(vis);
        if (m_vehicleSpriteSecondary) m_vehicleSpriteSecondary->setVisible(vis);
    }

    void update(float dt) {
        PlayerObject::update(dt);
        auto* pl = PlayLayer::get();
        bool isPrimary = (!pl || this == pl->m_player1);

        int modeIdx = getPlayerModeIndex(this);
        auto& asset = s_modeSkins[modeIdx];
        if (asset.frames.empty()) {
            if (m_fields->skinSprite) {
                m_fields->skinSprite->removeFromParent();
                m_fields->skinSprite = nullptr;
                m_fields->lastTex = nullptr;
                setDefaultPartsVisible(true);
            }
        } else {
            if (isPrimary) asset.tick(dt);
            auto* tex = asset.currentTex();
            if (tex) {
                if (!m_fields->skinSprite) {
                    m_fields->skinSprite = CCSprite::createWithTexture(tex);
                    m_fields->skinSprite->setZOrder(50);
                    this->addChild(m_fields->skinSprite);
                } else if (m_fields->lastTex != tex) {
                    m_fields->skinSprite->setTexture(tex);
                    auto sz = tex->getContentSize();
                    m_fields->skinSprite->setTextureRect({ 0, 0, sz.width, sz.height });
                }
                m_fields->lastTex = tex;

                auto sz = tex->getContentSize();
                float blockSide = 30.0f * getSkinScale();
                m_fields->skinSprite->setScaleX(blockSide / std::max(1.0f, sz.width));
                m_fields->skinSprite->setScaleY(blockSide / std::max(1.0f, sz.height));
                m_fields->skinSprite->setFlipX(this->isFlipX());
                m_fields->skinSprite->setFlipY(this->isFlipY());
                setDefaultPartsVisible(false);
            }
        }

        if (!s_trailSkin.frames.empty() && this->getParent()) {
            if (isPrimary) s_trailSkin.tick(dt);
            m_fields->trailSpawnTimer += dt;
            if (m_fields->trailSpawnTimer >= 0.028f) {
                m_fields->trailSpawnTimer = 0.0f;
                if (auto* tTex = s_trailSkin.currentTex()) {
                    auto* node = CCSprite::createWithTexture(tTex);
                    node->setPosition(this->getPosition());
                    auto tSz = tTex->getContentSize();
                    float side = 22.0f * getSkinScale();
                    node->setScaleX(side / std::max(1.0f, tSz.width));
                    node->setScaleY(side / std::max(1.0f, tSz.height));
                    node->setOpacity(210);
                    this->getParent()->addChild(node, std::max(0, this->getZOrder() - 1));
                    node->runAction(CCSequence::create(
                        CCSpawn::create(
                            CCFadeOut::create(0.32f),
                            CCScaleTo::create(0.32f, node->getScaleX() * 0.35f, node->getScaleY() * 0.35f),
                            nullptr
                        ),
                        CCRemoveSelf::create(),
                        nullptr
                    ));
                }
            }
        }
    }
};
class AutoLevelPopup : public geode::Popup {
protected:
    bool init() {
        if (!Popup::init(430.0f, 235.0f)) return false;
        this->setTitle("Auto Level & Song Beat-Drop Builder");
        auto sz = m_mainLayer->getContentSize();

        auto m = CCMenu::create();
        m->setPosition({ sz.width / 2, sz.height / 2 });
        m_mainLayer->addChild(m);

        const char* diffs[10] = {
            "Easy", "Normal", "Hard", "Harder", "Insane",
            "Easy Demon", "Med Demon", "Hard Demon", "Insane Demon", "Extreme Demon"
        };
        for (int i = 0; i < 10; ++i) {
            const char* bg = (i >= 5) ? "GJ_button_06.png" : "GJ_button_01.png";
            auto btn = CCMenuItemSpriteExtra::create(
                ButtonSprite::create(diffs[i], "goldFont.fnt", bg, 0.38f),
                this, menu_selector(AutoLevelPopup::onPickDiff)
            );
            btn->setTag(i);
            float gx = -156.0f + (i % 5) * 78.0f;
            float gy = 38.0f - (i / 5) * 52.0f;
            btn->setPosition({ gx, gy });
            m->addChild(btn);
        }

        auto note = CCLabelBMFont::create("Syncs gameplay, pulses & deco to your active song's beat drops!", "chatFont.fnt");
        note->setScale(0.54f);
        note->setColor({ 180, 255, 210 });
        note->setPosition({ sz.width / 2, 36.0f });
        m_mainLayer->addChild(note);
        return true;
    }

    void onPickDiff(CCObject* sender) {
        int tier = static_cast<CCMenuItemSpriteExtra*>(sender)->getTag();
        this->onClose(nullptr);
        if (auto* ed = LevelEditorLayer::get()) {
            generateAutoLevel(ed, tier);
        }
    }

public:
    static AutoLevelPopup* create() {
        auto r = new AutoLevelPopup();
        if (r && r->init()) { r->autorelease(); return r; }
        CC_SAFE_DELETE(r);
        return nullptr;
    }
};

class SkinManagerPopup : public geode::Popup {
protected:
    bool init() {
        if (!Popup::init(420.0f, 255.0f)) return false;
        this->setTitle("Per-Mode Skins & Custom GIF Trail");
        auto sz = m_mainLayer->getContentSize();

        auto m = CCMenu::create();
        m->setPosition({ sz.width / 2, sz.height / 2 });
        m_mainLayer->addChild(m);

        const char* names[8] = { "Cube", "Ship", "Ball", "UFO", "Wave", "Robot", "Spider", "Swing" };
        for (int i = 0; i < 8; ++i) {
            auto btn = CCMenuItemSpriteExtra::create(
                ButtonSprite::create(names[i], "goldFont.fnt", "GJ_button_01.png", 0.44f),
                this, menu_selector(SkinManagerPopup::onPickMode)
            );
            btn->setTag(i);
            float gx = -142.0f + (i % 4) * 95.0f;
            float gy = 56.0f - (i / 4) * 44.0f;
            btn->setPosition({ gx, gy });
            m->addChild(btn);
        }

        auto allBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("All Modes", "goldFont.fnt", "GJ_button_02.png", 0.48f),
            this, menu_selector(SkinManagerPopup::onPickAll)
        );
        allBtn->setPosition({ -118, -36 });
        m->addChild(allBtn);

        auto trailBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Trail GIF", "goldFont.fnt", "GJ_button_04.png", 0.48f),
            this, menu_selector(SkinManagerPopup::onPickTrail)
        );
        trailBtn->setPosition({ 0, -36 });
        m->addChild(trailBtn);

        auto clrTrailBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Clear Trail", "goldFont.fnt", "GJ_button_05.png", 0.48f),
            this, menu_selector(SkinManagerPopup::onClearTrail)
        );
        clrTrailBtn->setPosition({ 118, -36 });
        m->addChild(clrTrailBtn);

        auto clrAllBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Clear All Skins", "goldFont.fnt", "GJ_button_06.png", 0.50f),
            this, menu_selector(SkinManagerPopup::onClearAll)
        );
        clrAllBtn->setPosition({ 0, -86 });
        m->addChild(clrAllBtn);
        return true;
    }

    void onPickMode(CCObject* sender) {
        int m = static_cast<CCMenuItemSpriteExtra*>(sender)->getTag();
        this->onClose(nullptr);
        pickModeSkin(m, false);
    }

    void onPickAll(CCObject*) {
        this->onClose(nullptr);
        pickModeSkin(0, true);
    }

    void onPickTrail(CCObject*) {
        this->onClose(nullptr);
        pickTrailGif();
    }

    void onClearTrail(CCObject*) {
        s_trailSkin.clear();
        Notification::create("Restored Default Trail!", NotificationIcon::Info)->show();
    }

    void onClearAll(CCObject*) {
        clearAllCustomSkins();
        Notification::create("Cleared All Custom Skins!", NotificationIcon::Info)->show();
    }

public:
    static SkinManagerPopup* create() {
        auto r = new SkinManagerPopup();
        if (r && r->init()) { r->autorelease(); return r; }
        CC_SAFE_DELETE(r);
        return nullptr;
    }
};
struct GarageSkinHook : Modify<GarageSkinHook, GJGarageLayer> {
    struct Fields {
        TextInput* sizeInput = nullptr;
        CCSprite* previewSprite = nullptr;
        CCTexture2D* lastPreviewTex = nullptr;
    };

    bool init() {
        if (!GJGarageLayer::init()) return false;
        auto win = CCDirector::sharedDirector()->getWinSize();

        auto szLbl = CCLabelBMFont::create("Size:", "bigFont.fnt");
        szLbl->setScale(0.22f);
        szLbl->setPosition({ win.width - 96.0f, 82.0f });
        this->addChild(szLbl, 20);

        char buf[16];
        snprintf(buf, sizeof(buf), "%.2f", getSkinScale());
        m_fields->sizeInput = TextInput::create(46.0f, "1.0");
        m_fields->sizeInput->setString(buf);
        m_fields->sizeInput->setCommonFilter(CommonFilter::Float);
        m_fields->sizeInput->setPosition({ win.width - 52.0f, 82.0f });
        this->addChild(m_fields->sizeInput, 20);

        auto unlockLbl = CCLabelBMFont::create("Unlock All", "bigFont.fnt");
        unlockLbl->setScale(0.20f);
        unlockLbl->setAnchorPoint({ 0.0f, 0.5f });
        unlockLbl->setPosition({ 56.0f, win.height - 26.0f });
        this->addChild(unlockLbl, 20);

        auto m = CCMenu::create();
        m->setPosition({ 0, 0 });
        this->addChild(m, 20);

        auto unlockTog = CCMenuItemToggler::createWithStandardSprites(
            this, menu_selector(GarageSkinHook::onToggleUnlockAll), 0.55f
        );
        unlockTog->toggle(isUnlockIconsOn());
        unlockTog->setPosition({ 42.0f, win.height - 26.0f });
        m->addChild(unlockTog);

        auto pickBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Skins & Trail", "goldFont.fnt", "GJ_button_01.png", 0.46f),
            this, menu_selector(GarageSkinHook::onOpenSkinPopup)
        );
        pickBtn->setPosition({ win.width - 68.0f, 52.0f });
        m->addChild(pickBtn);

        auto clrBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Clear All", "goldFont.fnt", "GJ_button_06.png", 0.48f),
            this, menu_selector(GarageSkinHook::onClearGarageSkin)
        );
        clrBtn->setPosition({ win.width - 68.0f, 22.0f });
        m->addChild(clrBtn);

        this->scheduleUpdate();
        return true;
    }

    void onToggleUnlockAll(CCObject*) {
        bool nextState = !isUnlockIconsOn();
        Mod::get()->setSavedValue<bool>("unlock_icons", nextState);
        this->selectTab(m_iconType);
        Notification::create(nextState ? "Unlock All Icons: ON" : "Unlock All Icons: OFF", NotificationIcon::Info)->show();
    }

    void setPreviewPartsVisible(bool vis) {
        if (!m_playerObject) return;
        if (auto* children = m_playerObject->getChildren()) {
            for (auto* child : CCArrayExt<CCNode*>(children)) {
                if (child && child != m_fields->previewSprite) {
                    child->setVisible(vis);
                }
            }
        }
    }

    void update(float dt) {
        GJGarageLayer::update(dt);
        if (!m_playerObject) return;
        int mIdx = iconTypeToModeIndex(m_iconType);
        auto& asset = s_modeSkins[mIdx];
        if (asset.frames.empty()) {
            if (m_fields->previewSprite) {
                m_fields->previewSprite->removeFromParent();
                m_fields->previewSprite = nullptr;
                m_fields->lastPreviewTex = nullptr;
                setPreviewPartsVisible(true);
            }
            return;
        }
        asset.tick(dt);
        auto* tex = asset.currentTex();
        if (!tex) return;

        if (!m_fields->previewSprite) {
            m_fields->previewSprite = CCSprite::createWithTexture(tex);
            m_fields->previewSprite->setZOrder(50);
            m_playerObject->addChild(m_fields->previewSprite);
        } else if (m_fields->lastPreviewTex != tex) {
            m_fields->previewSprite->setTexture(tex);
            auto sz = tex->getContentSize();
            m_fields->previewSprite->setTextureRect({ 0, 0, sz.width, sz.height });
        }
        m_fields->lastPreviewTex = tex;
        auto sz = tex->getContentSize();
        float blockSide = 30.0f * getSkinScale();
        m_fields->previewSprite->setScaleX(blockSide / std::max(1.0f, sz.width));
        m_fields->previewSprite->setScaleY(blockSide / std::max(1.0f, sz.height));
        setPreviewPartsVisible(false);
    }

    void saveSizeInput() {
        if (!m_fields->sizeInput) return;
        float s = std::atof(m_fields->sizeInput->getString().c_str());
        if (s > 0.05f) Mod::get()->setSavedValue<double>("skin_scale", std::clamp(s, 0.2f, 5.0f));
    }

    void onOpenSkinPopup(CCObject*) {
        saveSizeInput();
        SkinManagerPopup::create()->show();
    }

    void onClearGarageSkin(CCObject*) {
        saveSizeInput();
        clearAllCustomSkins();
        s_trailSkin.clear();
        Notification::create("Restored Default Skins & Trail!", NotificationIcon::Info)->show();
    }
};

struct MenuServerBtnHook : Modify<MenuServerBtnHook, MenuLayer> {
    bool init() {
        if (!MenuLayer::init()) return false;
        auto win = CCDirector::sharedDirector()->getWinSize();
        auto btn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("GDPS", "goldFont.fnt", "GJ_button_03.png", 0.55f),
            this, menu_selector(MenuServerBtnHook::onOpenServer)
        );
        auto m = CCMenu::create();
        m->setPosition({ 45.0f, win.height - 25.0f });
        m->addChild(btn);
        this->addChild(m, 20);
        return true;
    }

    void onOpenServer(CCObject*) {
        ServerSwitchPopup::create()->show();
    }
};
static std::vector<int> extractTopColors(const asp::fs::Path& path) {
    std::vector<int> res;
    std::ifstream f(path.native(), std::ios::binary | std::ios::ate);
    if (!f.is_open()) return res;
    std::vector<unsigned char> buf(f.tellg());
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(buf.data()), buf.size())) return res;
    int w = 0, h = 0, c = 0;
    unsigned char* data = stbi_load_from_memory(buf.data(), (int)buf.size(), &w, &h, &c, 4);
    if (!data || w <= 0 || h <= 0) return res;

    std::map<int, int> counts;
    int step = std::max(1, (w * h) / 4000);
    for (int i = 0; i < w * h; i += step) {
        if (data[i * 4 + 3] < 100) continue;
        int qr = (data[i * 4] / 24) * 24, qg = (data[i * 4 + 1] / 24) * 24, qb = (data[i * 4 + 2] / 24) * 24;
        counts[(qr << 16) | (qg << 8) | qb]++;
    }
    stbi_image_free(data);

    std::vector<std::pair<int, int>> sorted(counts.begin(), counts.end());
    std::sort(sorted.begin(), sorted.end(), [](auto& a, auto& b) { return a.second > b.second; });
    for (size_t i = 0; i < std::min<size_t>(12, sorted.size()); ++i) res.push_back(sorted[i].first);
    return res;
}

class GifColorSelectPopup : public geode::Popup {
protected:
    asp::fs::Path m_path;
    GifCfg m_cfg;
    std::vector<int> m_colors;
    std::set<int> m_solidSelected;

    bool init(const asp::fs::Path& path, GifCfg cfg, std::vector<int> colors) {
        if (!Popup::init(400.0f, 245.0f)) return false;
        m_path = path; m_cfg = cfg; m_colors = colors;
        this->setTitle("Tap Colors to Make Solid");
        auto sz = m_mainLayer->getContentSize();

        auto m = CCMenu::create();
        m->setPosition({ sz.width / 2, sz.height / 2 });
        m_mainLayer->addChild(m);

        for (size_t i = 0; i < m_colors.size(); ++i) {
            int k = m_colors[i];
            ccColor3B col = { (GLubyte)((k >> 16) & 255), (GLubyte)((k >> 8) & 255), (GLubyte)(k & 255) };
            auto sq = CCLayerColor::create({ col.r, col.g, col.b, 255 }, 42.0f, 42.0f);
            sq->ignoreAnchorPointForPosition(false);
            sq->setAnchorPoint({ 0.5f, 0.5f });
            auto btn = CCMenuItemSpriteExtra::create(sq, this, menu_selector(GifColorSelectPopup::onToggleColor));
            btn->setTag((int)i);
            float gx = -132.0f + (i % 6) * 53.0f;
            float gy = 40.0f - (i / 6) * 56.0f;
            btn->setPosition({ gx, gy });
            m->addChild(btn);

            auto tag = CCLabelBMFont::create("PASS", "bigFont.fnt");
            tag->setScale(0.22f);
            tag->setPosition({ 21.0f, 21.0f });
            tag->setTag(500);
            sq->addChild(tag);
        }

        auto buildBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Build Color-Solid GIF", "goldFont.fnt", "GJ_button_01.png", 0.68f),
            this, menu_selector(GifColorSelectPopup::onBuild)
        );
        buildBtn->setPosition({ 0, -84 });
        m->addChild(buildBtn);
        return true;
    }

    void onToggleColor(CCObject* sender) {
        auto* btn = static_cast<CCMenuItemSpriteExtra*>(sender);
        int idx = btn->getTag();
        if (idx < 0 || idx >= (int)m_colors.size()) return;
        int k = m_colors[idx];
        bool isSolid = !m_solidSelected.count(k);
        if (isSolid) m_solidSelected.insert(k); else m_solidSelected.erase(k);
        if (auto* lbl = static_cast<CCLabelBMFont*>(btn->getNormalImage()->getChildByTag(500))) {
            lbl->setString(isSolid ? "SOLID" : "PASS");
            lbl->setColor(isSolid ? ccColor3B{ 120, 255, 120 } : ccColor3B{ 255, 255, 255 });
        }
    }

    void onBuild(CCObject*) {
        m_cfg.solidAll = false;
        m_cfg.solidKeys = m_solidSelected;
        auto p = m_path; auto c = m_cfg;
        this->onClose(nullptr);
        if (auto* ed = LevelEditorLayer::get()) importGif(ed, p, c);
    }

public:
    static GifColorSelectPopup* create(const asp::fs::Path& path, GifCfg cfg, std::vector<int> colors) {
        auto r = new GifColorSelectPopup();
        if (r && r->init(path, cfg, std::move(colors))) { r->autorelease(); return r; }
        CC_SAFE_DELETE(r);
        return nullptr;
    }
};
class GifPopup : public geode::Popup {
protected:
    TextInput *m_w = nullptr, *m_f = nullptr, *m_s = nullptr, *m_skinSz = nullptr;
    CCMenuItemToggler *m_unl = nullptr, *m_fit = nullptr, *m_sol = nullptr, *m_ico = nullptr;

    bool init() {
        if (!Popup::init(450.0f, 265.0f)) return false;
        this->setTitle("GIF Importer, Auto-Level, Skins & GDPS");
        auto sz = m_mainLayer->getContentSize();

        auto row = [&](const char* t, const char* d, float x, CommonFilter flt, TextInput*& o) {
            auto l = CCLabelBMFont::create(t, "bigFont.fnt");
            l->setScale(0.22f);
            l->setPosition({ sz.width / 2 + x - 28, sz.height - 54 });
            m_mainLayer->addChild(l);
            o = TextInput::create(44.0f, d);
            o->setString(d);
            o->setCommonFilter(flt);
            o->setPosition({ sz.width / 2 + x + 22, sz.height - 54 });
            m_mainLayer->addChild(o);
        };
        char sBuf[16];
        snprintf(sBuf, sizeof(sBuf), "%.1f", getSkinScale());
        row("Width:", "96", -155, CommonFilter::Uint, m_w);
        row("Frames:", "0", -52, CommonFilter::Uint, m_f);
        row("Speed:", "1.0", 52, CommonFilter::Float, m_s);
        row("SkinSz:", sBuf, 155, CommonFilter::Float, m_skinSz);

        auto m = CCMenu::create();
        m->setPosition({ sz.width / 2, sz.height / 2 });
        m_mainLayer->addChild(m);

        auto tog = [&](const char* t, float x, float y, bool on, CCMenuItemToggler*& o) {
            o = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.48f);
            o->toggle(on);
            o->setPosition({ x, y });
            m->addChild(o);
            auto l = CCLabelBMFont::create(t, "bigFont.fnt");
            l->setScale(0.20f);
            l->setAnchorPoint({ 0, 0.5f });
            l->setPosition({ sz.width / 2 + x + 13, sz.height / 2 + y });
            m_mainLayer->addChild(l);
        };
        tog("Auto-Fit", -185, 24, true, m_fit);
        tog("Unlock", -82, 24, false, m_unl);
        tog("All Solid", 12, 24, false, m_sol);
        tog("All Icons", 112, 24, isUnlockIconsOn(), m_ico);

        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.46f), this, menu_selector(GifPopup::onPick));
        btn->setPosition({ -142, -30 }); m->addChild(btn);

        auto colBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Solid by Color", "goldFont.fnt", "GJ_button_02.png", 0.46f), this, menu_selector(GifPopup::onPickColor));
        colBtn->setPosition({ 0, -30 }); m->addChild(colBtn);

        auto autoLvlBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Auto Level", "goldFont.fnt", "GJ_button_05.png", 0.46f), this, menu_selector(GifPopup::onAutoLevel));
        autoLvlBtn->setPosition({ 142, -30 }); m->addChild(autoLvlBtn);

        auto skinBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Skins & Trail", "goldFont.fnt", "GJ_button_04.png", 0.44f), this, menu_selector(GifPopup::onOpenSkins));
        skinBtn->setPosition({ -155, -86 }); m->addChild(skinBtn);

        auto clearBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Clear Skins", "goldFont.fnt", "GJ_button_06.png", 0.44f), this, menu_selector(GifPopup::onClearSkin));
        clearBtn->setPosition({ -52, -86 }); m->addChild(clearBtn);

        auto multBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Safe Multi", "goldFont.fnt", "GJ_button_05.png", 0.44f), this, menu_selector(GifPopup::onLootMult));
        multBtn->setPosition({ 52, -86 }); m->addChild(multBtn);

        auto srvBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Servers", "goldFont.fnt", "GJ_button_03.png", 0.44f), this, menu_selector(GifPopup::onServerSwitch));
        srvBtn->setPosition({ 155, -86 }); m->addChild(srvBtn);
        return true;
    }

    GifCfg readCfg() {
        if (m_ico) Mod::get()->setSavedValue<bool>("unlock_icons", m_ico->isToggled());
        if (m_skinSz) {
            float sk = std::atof(m_skinSz->getString().c_str());
            if (sk > 0.05f) Mod::get()->setSavedValue<double>("skin_scale", std::clamp(sk, 0.2f, 5.0f));
        }
        GifCfg cfg;
        cfg.fit = m_fit && m_fit->isToggled();
        cfg.unl = m_unl && m_unl->isToggled();
        cfg.solidAll = m_sol && m_sol->isToggled();
        int w = std::atoi(m_w->getString().c_str());
        int f = std::atoi(m_f->getString().c_str());
        float s = std::atof(m_s->getString().c_str());
        cfg.w = cfg.unl ? (w >= 4 ? w : 150) : (w >= 8 && w <= 140 ? w : 96);
        cfg.f = cfg.unl ? 0 : std::max(0, f);
        cfg.spd = (s > 0.05f) ? s : 1.0f;
        return cfg;
    }

    void onAutoLevel(CCObject*) { readCfg(); this->onClose(nullptr); AutoLevelPopup::create()->show(); }
    void onServerSwitch(CCObject*) { readCfg(); this->onClose(nullptr); ServerSwitchPopup::create()->show(); }
    void onLootMult(CCObject*) { readCfg(); this->onClose(nullptr); LootMultPopup::create()->show(); }
    void onOpenSkins(CCObject*) { readCfg(); this->onClose(nullptr); SkinManagerPopup::create()->show(); }
    void onClearSkin(CCObject*) {
        readCfg();
        clearAllCustomSkins();
        s_trailSkin.clear();
        Notification::create("Restored Normal Skins & Trail!", NotificationIcon::Info)->show();
    }

    void onPick(CCObject*) {
        GifCfg cfg = readCfg();
        utils::file::FilePickOptions opts;
        this->onClose(nullptr);
        async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [cfg](auto res) {
            if (res.isOk()) if (auto opt = res.unwrap()) if (auto* ed = LevelEditorLayer::get()) importGif(ed, opt.value(), cfg);
        });
    }

    void onPickColor(CCObject*) {
        GifCfg cfg = readCfg();
        utils::file::FilePickOptions opts;
        this->onClose(nullptr);
        async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [cfg](auto res) {
            if (res.isOk()) if (auto opt = res.unwrap()) {
                auto cols = extractTopColors(opt.value());
                if (cols.empty()) {
                    if (auto* ed = LevelEditorLayer::get()) importGif(ed, opt.value(), cfg);
                } else {
                    GifColorSelectPopup::create(opt.value(), cfg, cols)->show();
                }
            }
        });
    }

public:
    static GifPopup* create() {
        auto r = new GifPopup();
        if (r && r->init()) { r->autorelease(); return r; }
        CC_SAFE_DELETE(r);
        return nullptr;
    }
};

struct GifEditorUI : Modify<GifEditorUI, EditorUI> {
    bool init(LevelEditorLayer* ed) {
        if (!EditorUI::init(ed)) return false;
        auto btn = CCMenuItemSpriteExtra::create(CircleButtonSprite::createWithSpriteFrameName("GJ_plusBtn_001.png", 0.85f, CircleBaseColor::Green, CircleBaseSize::Small), this, menu_selector(GifEditorUI::onBtn));
        auto m = CCMenu::create();
        m->setPosition({ 185.0f, CCDirector::sharedDirector()->getWinSize().height - 25.0f });
        m->addChild(btn);
        this->addChild(m, 10);
        return true;
    }
    void onBtn(CCObject*) { GifPopup::create()->show(); }
};
