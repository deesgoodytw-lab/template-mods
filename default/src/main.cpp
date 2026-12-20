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
#include <array>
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
    int w = 96;
    int f = 0;
    float spd = 1.0f;
    bool unl = false;
    bool fit = true;
    bool solidAll = false;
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
        for (auto& sf : frames) if (sf.tex) sf.tex->release();
        frames.clear(); idx = 0; timer = 0.0f;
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
        return frames.empty() ? nullptr : frames[idx % (int)frames.size()].tex;
    }
};

static std::array<AnimAsset, 8> s_modeSkins;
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
    double val = Mod::get()->getSavedValue<double>("skin_scale", 1.0);
    return std::clamp((float)val, 0.2f, 5.0f);
}

static bool isSafeCurrencyKey(const std::string& k) {
    if (k == "4" || k == "5" || k == "6" || k == "8" ||
        k == "12" || k == "28" || k == "29" || k == "40") return false;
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
            float rawSec = (dly && dly[i] > 0) ? ((dly[i] > 15) ? (dly[i] / 1000.0f) : (dly[i] / 100.0f)) : 0.12f;
            target.frames.push_back({ tex, std::clamp(rawSec, 0.05f, 2.0f) });
        } else delete tex;
    }
    if (dly) stbi_image_free(dly);
    stbi_image_free(data);
    return !target.frames.empty();
}

static void pickModeSkin(int modeIdx, bool applyAll) {
    async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, {}), [modeIdx, applyAll](auto res) {
        if (res.isOk()) if (auto opt = res.unwrap()) {
            if (applyAll) {
                bool okAny = false;
                for (int i = 0; i < 8; ++i) if (decodeGifIntoAsset(opt.value(), s_modeSkins[i])) okAny = true;
                Notification::create(okAny ? "Applied Skin to ALL Modes!" : "Failed to load file.", okAny ? NotificationIcon::Success : NotificationIcon::Error)->show();
            } else {
                bool ok = decodeGifIntoAsset(opt.value(), s_modeSkins[std::clamp(modeIdx, 0, 7)]);
                Notification::create(ok ? "Mode Skin Applied!" : "Failed to load file.", ok ? NotificationIcon::Success : NotificationIcon::Error)->show();
            }
        }
    });
}

static void pickTrailGif() {
    async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, {}), [](auto res) {
        if (res.isOk()) if (auto opt = res.unwrap()) {
            bool ok = decodeGifIntoAsset(opt.value(), s_trailSkin);
            Notification::create(ok ? "Custom GIF Trail Applied!" : "Failed to load trail.", ok ? NotificationIcon::Success : NotificationIcon::Error)->show();
        }
    });
}

static void clearAllCustomSkins() {
    for (int i = 0; i < 8; ++i) s_modeSkins[i].clear();
}
static int quantKey(unsigned char r, unsigned char g, unsigned char b) {
    return (((r / 12) * 12) << 16) | (((g / 12) * 12) << 8) | ((b / 12) * 12);
}

static bool sameCol(const unsigned char* a, const unsigned char* b) {
    return std::abs((int)a[0] - b[0]) <= 14 && std::abs((int)a[1] - b[1]) <= 14 && std::abs((int)a[2] - b[2]) <= 14;
}

static int getChan(unsigned char r, unsigned char g, unsigned char b, std::map<int, int>& pal, int& nc, std::string& ts) {
    int k = quantKey(r, g, b);
    int qr = (k >> 16) & 255, qg = (k >> 8) & 255, qb = k & 255;
    if (pal.count(k)) return pal[k];
    if (nc <= 940) {
        int ch = nc++; pal[k] = ch;
        ts += fmt::format("1,899,2,0,3,{},7,{},8,{},9,{},10,0,23,{};", 300 + (ch % 300), qr, qg, qb, ch);
        return ch;
    }
    int bestCh = 10, bestDist = 99999999;
    for (auto const& [pk, pch] : pal) {
        int pr = (pk >> 16) & 255, pg = (pk >> 8) & 255, pb = pk & 255;
        int dist = (qr - pr) * (qr - pr) + (qg - pg) * (qg - pg) + (qb - pb) * (qb - pb);
        if (dist < bestDist) { bestDist = dist; bestCh = pch; }
    }
    return pal[k] = bestCh;
}

static bool isKeySolid(int k, const GifCfg& cfg) {
    if (cfg.solidAll) return true;
    int r = (k >> 16) & 255, g = (k >> 8) & 255, b = k & 255;
    for (int sk : cfg.solidKeys) {
        if (std::abs(r - ((sk >> 16) & 255)) + std::abs(g - ((sk >> 8) & 255)) + std::abs(b - (sk & 255)) <= 72) return true;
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
    float bs = std::clamp(22.0f / (float)outW, 0.06f, 0.5f), st = 29.5f * bs, s9 = bs * 4.0f;
    size_t stride = (size_t)w * h * 4;
    int nc = 10; std::map<int, int> pal;
    std::string lvl = "1,1007,2,0,3,240,51,996,10,0;";
    std::vector<unsigned char> row(outW * 4);
    for (int i = 0; i < totF; ++i) {
        int fg = 100 + i;
        const unsigned char* ptr = data + (i * stride);
        float rawSec = (dly && dly[i] > 0) ? ((dly[i] > 15) ? (dly[i] / 1000.0f) : (dly[i] / 100.0f)) : 0.12f;
        float delay = std::clamp(rawSec / std::max(0.1f, cfg.spd), 0.04f, 2.5f);

        for (int y = 0; y < outH; ++y) {
            int y0 = (y * h) / outH, y1 = std::max(y0 + 1, ((y + 1) * h) / outH);
            for (int x = 0; x < outW; ++x) {
                int x0 = (x * w) / outW, x1 = std::max(x0 + 1, ((x + 1) * w) / outW);
                int sr = 0, sg = 0, sb = 0, sa = 0, cnt = 0;
                for (int py = y0; py < y1; ++py) {
                    for (int px = x0; px < x1; ++px) {
                        size_t idx = ((size_t)py * w + px) * 4;
                        sr += ptr[idx]; sg += ptr[idx + 1]; sb += ptr[idx + 2]; sa += ptr[idx + 3]; ++cnt;
                    }
                }
                row[x * 4] = cnt ? sr / cnt : 0; row[x * 4 + 1] = cnt ? sg / cnt : 0;
                row[x * 4 + 2] = cnt ? sb / cnt : 0; row[x * 4 + 3] = cnt ? sa / cnt : 0;
            }
            for (int x = 0; x < outW; ) {
                if (row[x * 4 + 3] < 100) { ++x; continue; }
                int run = 1;
                while (x + run < outW && row[(x + run) * 4 + 3] >= 100 && sameCol(&row[x * 4], &row[(x + run) * 4])) ++run;
                unsigned char r = row[x * 4], g = row[x * 4 + 1], b = row[x * 4 + 2];
                int ch = getChan(r, g, b, pal, nc, lvl);
                float bx = 210.0f + (x + (run - 1) * 0.5f) * st, by = 135.0f + (outH - 1 - y) * st;
                lvl += fmt::format("1,917,2,{:.2f},3,{:.2f},21,{},22,{},128,{:.3f},129,{:.3f}{};", bx, by, ch, ch, s9 * run * 1.03f, s9 * 1.04f, (totF > 1) ? fmt::format(",57,{}", fg) : "");
                if (isKeySolid(quantKey(r, g, b), cfg)) {
                    lvl += fmt::format("1,1,2,{:.2f},3,{:.2f},128,{:.3f},129,{:.3f}{};", bx, by, bs * run, bs, (totF > 1) ? fmt::format(",57,{}.996", fg) : ",57,996");
                }
                x += run;
            }
        }
        if (totF > 1) {
            int sg = 300 + i, pf = 100 + (i == 0 ? totF - 1 : i - 1), ns = 300 + ((i + 1) % totF);
            float cx = 120.0f + i * 20.0f;
            if (i > 0) lvl += fmt::format("1,1049,2,30,3,{},51,{},56,0;", 300 + i * 12, fg);
            lvl += fmt::format("1,1049,2,{:.1f},3,390,51,{},56,0,57,{},62,1,87,1;1,1049,2,{:.1f},3,360,51,{},56,1,57,{},62,1,87,1;1,1268,2,{:.1f},3,420,51,{},63,{:.3f},57,{},62,1,87,1;", cx - 1.0f, pf, sg, cx + 1.0f, fg, sg, cx + 2.0f, ns, delay, sg);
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
            if (custom.find("://") == std::string::npos) custom = "https://" + custom;
            std::string url = req->getUrl();
            std::string host = std::string("boomlings") + ".com";
            std::string wwwHost = std::string("www.") + host;
            std::array<std::string, 4> targets = {
                "https://" + wwwHost + "/database", "http://" + wwwHost + "/database",
                "https://" + host + "/database", "http://" + host + "/database"
            };
            for (const auto& prefix : targets) {
                if (url.rfind(prefix, 0) == 0) { url.replace(0, prefix.size(), custom); req->setUrl(url.c_str()); break; }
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
    std::string audioFile = (ed && ed->m_level) ? std::string(ed->m_level->getAudioFileName()) : "";
    std::vector<unsigned char> raw;
    if (!audioFile.empty()) {
        std::ifstream f(CCFileUtils::sharedFileUtils()->fullPathForFilename(audioFile.c_str(), false), std::ios::binary | std::ios::ate);
        if (f.is_open()) {
            size_t cap = std::min<size_t>((size_t)f.tellg(), 10 * 1024 * 1024);
            raw.resize(cap); f.seekg(0, std::ios::beg); f.read(reinterpret_cast<char*>(raw.data()), cap);
        }
    }
    int count = std::clamp(totalBeatsFallback, 80, 260);
    if (raw.size() > 8192) {
        size_t chunk = raw.size() / count;
        std::vector<float> vals(count, 0.0f);
        float maxV = 0.001f;
        for (int i = 0; i < count; ++i) {
            size_t start = i * chunk, end = std::min(raw.size(), start + chunk);
            size_t step = std::max<size_t>(1, (end - start) / 320);
            double acc = 0.0; int samples = 0;
            for (size_t j = start + step; j < end; j += step) { acc += std::abs((int)raw[j] - (int)raw[j - step]); ++samples; }
            vals[i] = samples ? (float)(acc / samples) : 0.5f;
            maxV = std::max(maxV, vals[i]);
        }
        for (int i = 0; i < count; ++i) {
            float norm = vals[i] / maxV, prev = (i > 0) ? (vals[i - 1] / maxV) : norm;
            beats.push_back({ i * 0.42f, norm, (norm > 0.65f) && (norm - prev > 0.12f || norm > 0.80f) });
        }
    } else {
        for (int i = 0; i < count; ++i) {
            bool drop = (i >= 24 && ((i % 32) < 16));
            beats.push_back({ i * 0.42f, drop ? 0.92f : (0.35f + 0.45f * ((float)(i % 32) / 32.0f)), drop });
        }
    }
    return beats;
}
static void generateAutoLevel(LevelEditorLayer* ed, int diffTier) {
    if (!ed) return;
    auto beats = analyzeSongBeats(ed, 130 + diffTier * 10);
    std::mt19937 rng(2026 + diffTier * 131);
    using RGB = std::array<int, 3>;
    std::array<std::array<RGB, 4>, 5> palettes = {{
        {{ {{12, 22, 58}}, {{30, 185, 255}}, {{160, 248, 255}}, {{255, 70, 175}} }},
        {{ {{42, 10, 58}}, {{225, 45, 205}}, {{255, 165, 245}}, {{70, 235, 255}} }},
        {{ {{56, 8, 12}},  {{255, 36, 36}},  {{255, 185, 85}},  {{255, 240, 180}} }},
        {{ {{10, 44, 30}}, {{30, 235, 130}}, {{190, 255, 215}}, {{255, 215, 65}} }},
        {{ {{28, 18, 56}}, {{255, 180, 30}}, {{255, 245, 170}}, {{160, 95, 255}} }}
    }};
    auto& pal = palettes[(diffTier >= 7) ? 2 : (diffTier % 5)];
    std::string lvl = fmt::format(
        "1,899,2,0,3,300,7,{},8,{},9,{},10,0,23,1000;1,899,2,0,3,330,7,{},8,{},9,{},10,0,23,1001;"
        "1,899,2,0,3,360,7,{},8,{},9,{},10,0,23,10;1,899,2,0,3,390,7,{},8,{},9,{},10,0,23,11;1,899,2,0,3,420,7,{},8,{},9,{},10,0,23,12;",
        pal[0][0], pal[0][1], pal[0][2], pal[0][0] / 2, pal[0][1] / 2, pal[0][2] / 2,
        pal[1][0], pal[1][1], pal[1][2], pal[2][0], pal[2][1], pal[2][2], pal[3][0], pal[3][1], pal[3][2]
    );
    int startSpeedObj = (diffTier <= 1) ? 200 : (diffTier <= 4 ? 201 : (diffTier <= 7 ? 202 : 203));
    float speedX = (diffTier <= 1) ? 251.0f : (diffTier <= 4 ? 311.0f : (diffTier <= 7 ? 387.0f : 468.0f));
    lvl += fmt::format("1,{},2,165,3,75;", startSpeedObj);

    int curMode = 0;
    std::array<int, 5> modePortals = { 12, 13, 47, 111, 660 };
    float curY = 45.0f;

    for (size_t i = 0; i < beats.size(); ++i) {
        const auto& b = beats[i];
        float x = 285.0f + b.timeSec * speedX;
        if (b.isDrop || (i % 2 == 0)) {
            const auto& c = b.isDrop ? pal[2] : pal[1];
            lvl += fmt::format("1,1006,2,{:.1f},3,450,7,{},8,{},9,{},45,0.03,46,0.04,47,0.18,51,{};", x, c[0], c[1], c[2], b.isDrop ? 1000 : 11);
            if (b.isDrop && diffTier >= 4 && (i % 4 == 0)) lvl += fmt::format("1,1520,2,{:.1f},3,480,75,1.8,84,0.14;", x);
        }
        if (b.isDrop && i > 8 && (i % 14 == 0)) {
            curMode = (curMode + 1) % ((diffTier <= 2) ? 3 : 5);
            curY = (curMode == 1 || curMode == 3 || curMode == 4) ? 150.0f : 45.0f;
            lvl += fmt::format("1,{},2,{:.1f},3,{:.1f};", modePortals[curMode], x - 15.0f, curY + 30.0f);
            if (diffTier >= 5) lvl += fmt::format("1,203,2,{:.1f},3,{:.1f};", x + 15.0f, curY + 60.0f);
        }
        if (i % 3 == 0) lvl += fmt::format("1,211,2,{:.1f},3,{:.1f},21,12,22,12,128,1.5,129,2.2;", x, 255.0f + (float)((i % 3) * 30.0f));
        if (curMode == 0 || curMode == 2) {
            int stepChoice = (int)(rng() % 3);
            if (b.isDrop && diffTier >= 2) curY = std::clamp(curY + (stepChoice == 0 ? 30.0f : (stepChoice == 1 ? -30.0f : 0.0f)), 45.0f, 165.0f);
            else if (i % 4 == 0) curY = 45.0f;
            for (int bxOff = -1; bxOff <= 2; ++bxOff) {
                float bx = x + bxOff * 30.0f;
                lvl += fmt::format("1,1,2,{:.1f},3,{:.1f},21,10,22,11;1,211,2,{:.1f},3,{:.1f},21,11,22,12,128,0.78,129,0.78;", bx, curY, bx, curY);
                for (float py = curY - 30.0f; py >= 15.0f; py -= 30.0f) lvl += fmt::format("1,1,2,{:.1f},3,{:.1f},21,10,22,10;", bx, py);
            }
            if (b.isDrop || (i % (diffTier >= 5 ? 1 : 2) == 0)) {
                if (curMode == 2) lvl += fmt::format("1,{},2,{:.1f},3,{:.1f};", (diffTier >= 5 && b.isDrop) ? 84 : 36, x + 45.0f, curY + 45.0f);
                else if (b.isDrop && diffTier >= 4) {
                    int orbId = (diffTier >= 7 && (i % 3 == 0)) ? 1330 : (diffTier >= 6 ? 141 : 36);
                    lvl += fmt::format("1,8,2,{:.1f},3,{:.1f},21,12;", x + 15.0f, curY + 30.0f);
                    if (diffTier >= 6) lvl += fmt::format("1,8,2,{:.1f},3,{:.1f},21,12;", x + 45.0f, curY + 30.0f);
                    lvl += fmt::format("1,{},2,{:.1f},3,{:.1f};", orbId, x + 30.0f, curY + 75.0f);
                } else {
                    lvl += fmt::format("1,8,2,{:.1f},3,{:.1f},21,12;", x + 15.0f, curY + 30.0f);
                    if (diffTier >= 5) lvl += fmt::format("1,8,2,{:.1f},3,{:.1f},21,12;", x + 45.0f, curY + 30.0f);
                }
            }
            lvl += fmt::format("1,1705,2,{:.1f},3,{:.1f},21,12,128,0.85,129,0.85;", x + 15.0f, curY + 175.0f);
        } else {
            float gap = std::max(90.0f, 195.0f - diffTier * 10.5f);
            float center = std::clamp(155.0f + std::sin((float)i * 0.72f) * (b.isDrop ? 62.0f : 32.0f), 95.0f, 230.0f);
            float botY = center - gap * 0.5f, topY = center + gap * 0.5f;
            lvl += fmt::format("1,1,2,{:.1f},3,{:.1f},21,10,22,11;1,211,2,{:.1f},3,{:.1f},21,11,22,12,128,0.8,129,0.8;1,1,2,{:.1f},3,{:.1f},21,10,22,11;1,211,2,{:.1f},3,{:.1f},21,11,22,12,128,0.8,129,0.8;", x, botY, x, botY, x, topY, x, topY);
            if (b.isDrop && diffTier >= 4 && (i % 3 == 0)) lvl += fmt::format("1,1705,2,{:.1f},3,{:.1f},21,12,128,0.62,129,0.62;", x + 15.0f, center);
        }
    }
    ed->createObjectsFromString(lvl, true, true);
    ed->updateOptions();
    std::array<const char*, 10> diffNames = { "Easy", "Normal", "Hard", "Harder", "Insane", "Easy Demon", "Med Demon", "Hard Demon", "Insane Demon", "Extreme Demon" };
    Notification::create(fmt::format("Built {} ({} Beats)!", diffNames[std::clamp(diffTier, 0, 9)], beats.size()), NotificationIcon::Success)->show();
}
static void buildRhythmLevel(LevelEditorLayer* ed, const asp::fs::Path& gifPath, int diffTier) {
    if (!ed) return;
    GifCfg bgCfg;
    bgCfg.fit = true;
    bgCfg.unl = false;
    bgCfg.solidAll = false;
    importGif(ed, gifPath, bgCfg);

    auto beats = analyzeSongBeats(ed, 120 + diffTier * 20);
    float speedX = (diffTier == 0) ? 251.0f : (diffTier == 1 ? 311.0f : (diffTier == 2 ? 387.0f : 468.0f));
    int noteStep = (diffTier == 0) ? 3 : (diffTier == 1 ? 2 : 1);

    std::string lvl;
    lvl += "1,1817,2,60,3,330,80,1,77,3;";
    lvl += "1,1615,2,180,3,275,80,1,20,1;";
    lvl += "1,1811,2,90,3,330,80,1,77,0,88,0,51,999,56,1;";
    lvl += "1,1049,2,30,3,330,51,999,56,0;";
    lvl += "1,1,2,465,3,75,57,999,128,1.2,129,2.5;";

    std::array<const char*, 4> labels = { "EASY", "MEDIUM", "HARD", "DEMON" };
    for (int d = 0; d < 4; ++d) {
        float lx = 180.0f + d * 60.0f;
        lvl += fmt::format("1,914,2,{:.1f},3,225,31,{};", lx, labels[d]);
        lvl += fmt::format("1,1595,2,{:.1f},3,195,51,{},82,1;", lx, 700 + d);
    }
    lvl += "1,914,2,210,3,150,31,SPEED UP;1,1595,2,210,3,125,51,710,82,1;";
    lvl += "1,914,2,330,3,150,31,AUTO PLAY;1,1595,2,330,3,125,51,711,82,1;";
    lvl += "1,1049,2,30,3,360,51,710,56,0;";
    lvl += "1,1049,2,30,3,390,51,711,56,0;";

    int startSpeed = (diffTier == 0) ? 200 : (diffTier == 1 ? 201 : (diffTier == 2 ? 202 : 203));
    lvl += fmt::format("1,{},2,435,3,75;", startSpeed);
    lvl += "1,202,2,450,3,75,57,710;";
    lvl += "1,75,2,495,3,75;";

    float lastX = 510.0f;
    for (size_t i = 0; i < beats.size(); ++i) {
        const auto& b = beats[i];
        float x = 510.0f + b.timeSec * speedX;
        lastX = x;
        lvl += fmt::format("1,1,2,{:.1f},3,45,21,10,22,11;", x);
        lvl += fmt::format("1,211,2,{:.1f},3,45,21,11,22,12,128,0.8,129,0.8;", x);

        if ((int)i % noteStep == 0 || b.isDrop) {
            int orbId = b.isDrop ? 141 : 36;
            lvl += fmt::format("1,{},2,{:.1f},3,95;", orbId, x);
            lvl += fmt::format("1,35,2,{:.1f},3,62,57,711;", x - 8.0f);
            lvl += fmt::format("1,1817,2,{:.1f},3,68,11,1,80,1,77,-1,62,1;", x + 22.0f);
            lvl += fmt::format("1,1006,2,{:.1f},3,68,11,1,7,255,8,30,9,30,45,0.02,46,0.05,47,0.15,51,1000,62,1;", x + 22.0f);
        }
    }
    lvl += fmt::format("1,74,2,{:.1f},3,75;", lastX + 45.0f);

    ed->createObjectsFromString(lvl, true, true);
    ed->updateOptions();
    Notification::create("Built Endless Rhythm Level (Toggleable Auto-Play + 3 Lives)!", NotificationIcon::Success)->show();
}
struct SafeStatMultiplierHook : Modify<SafeStatMultiplierHook, GameStatsManager> {
    void incrementStat(const char* key, int amount) {
        int mult = getLootMult();
        if (mult > 1 && amount > 0 && key && isSafeCurrencyKey(key)) {
            amount = (int)std::min<long long>((long long)amount * mult, 1000000000LL);
        }
        GameStatsManager::incrementStat(key, amount);
    }
    bool isItemUnlocked(UnlockType type, int id) {
        return isUnlockIconsOn() ? true : GameStatsManager::isItemUnlocked(type, id);
    }
};

struct AllCurrencyLevelHook : Modify<AllCurrencyLevelHook, PlayLayer> {
    struct Fields { bool rewarded = false; };
    void resetLevel() { m_fields->rewarded = false; PlayLayer::resetLevel(); }
    void levelComplete() {
        PlayLayer::levelComplete();
        if (getLootMult() > 1 && !m_isPracticeMode && !m_fields->rewarded) {
            m_fields->rewarded = true;
            if (auto* gsm = GameStatsManager::sharedState()) {
                gsm->incrementStat("14", 25); gsm->incrementStat("13", 5); gsm->incrementStat("21", 1);
                for (int s = 16; s <= 27; ++s) if (s != 21 && s != 22) gsm->incrementStat(std::to_string(s).c_str(), 1);
            }
        }
    }
};

struct OptionalIconUnlockHook : Modify<OptionalIconUnlockHook, GameManager> {
    bool isIconUnlocked(int id, IconType type) { return isUnlockIconsOn() ? true : GameManager::isIconUnlocked(id, type); }
    bool isColorUnlocked(int id, UnlockType type) { return isUnlockIconsOn() ? true : GameManager::isColorUnlocked(id, type); }
};

struct CustomPlayerSkinHook : Modify<CustomPlayerSkinHook, PlayerObject> {
    struct Fields { CCSprite* skinSprite = nullptr; CCTexture2D* lastTex = nullptr; float trailSpawnTimer = 0.0f; };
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
        auto& asset = s_modeSkins[getPlayerModeIndex(this)];
        if (asset.frames.empty()) {
            if (m_fields->skinSprite) { m_fields->skinSprite->removeFromParent(); m_fields->skinSprite = nullptr; m_fields->lastTex = nullptr; setDefaultPartsVisible(true); }
        } else {
            if (isPrimary) asset.tick(dt);
            if (auto* tex = asset.currentTex()) {
                if (!m_fields->skinSprite) { m_fields->skinSprite = CCSprite::createWithTexture(tex); m_fields->skinSprite->setZOrder(50); this->addChild(m_fields->skinSprite); }
                else if (m_fields->lastTex != tex) { m_fields->skinSprite->setTexture(tex); auto sz = tex->getContentSize(); m_fields->skinSprite->setTextureRect({ 0, 0, sz.width, sz.height }); }
                m_fields->lastTex = tex; auto sz = tex->getContentSize(); float side = 30.0f * getSkinScale();
                m_fields->skinSprite->setScaleX(side / std::max(1.0f, sz.width)); m_fields->skinSprite->setScaleY(side / std::max(1.0f, sz.height));
                m_fields->skinSprite->setFlipX(this->isFlipX()); m_fields->skinSprite->setFlipY(this->isFlipY());
                setDefaultPartsVisible(false);
            }
        }
        if (!s_trailSkin.frames.empty() && this->getParent()) {
            if (isPrimary) s_trailSkin.tick(dt);
            m_fields->trailSpawnTimer += dt;
            if (m_fields->trailSpawnTimer >= 0.028f) {
                m_fields->trailSpawnTimer = 0.0f;
                if (auto* tTex = s_trailSkin.currentTex()) {
                    auto* node = CCSprite::createWithTexture(tTex); node->setPosition(this->getPosition());
                    auto tSz = tTex->getContentSize(); float side = 22.0f * getSkinScale();
                    node->setScaleX(side / std::max(1.0f, tSz.width)); node->setScaleY(side / std::max(1.0f, tSz.height)); node->setOpacity(210);
                    this->getParent()->addChild(node, std::max(0, this->getZOrder() - 1));
                    node->runAction(CCSequence::create(CCSpawn::create(CCFadeOut::create(0.32f), CCScaleTo::create(0.32f, node->getScaleX() * 0.35f, node->getScaleY() * 0.35f), nullptr), CCRemoveSelf::create(), nullptr));
                }
            }
        }
    }
};
class ServerSwitchPopup : public geode::Popup {
protected:
    TextInput* m_urlInput = nullptr;
    bool init() {
        if (!Popup::init(380.0f, 195.0f)) return false;
        this->setTitle("GDPS / Server Switcher");
        auto sz = m_mainLayer->getContentSize();
        auto lbl = CCLabelBMFont::create("Server Database URL:", "bigFont.fnt"); lbl->setScale(0.24f); lbl->setPosition({ sz.width / 2, sz.height - 52 }); m_mainLayer->addChild(lbl);
        m_urlInput = TextInput::create(320.0f, "https://your-gdps.com"); m_urlInput->setString(getCustomServerUrl()); m_urlInput->setCommonFilter(CommonFilter::Any); m_urlInput->setPosition({ sz.width / 2, sz.height - 84 }); m_mainLayer->addChild(m_urlInput);
        auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        auto saveBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Save Server", "goldFont.fnt", "GJ_button_01.png", 0.56f), this, menu_selector(ServerSwitchPopup::onSave)); saveBtn->setPosition({ -82, -52 }); m->addChild(saveBtn);
        auto resetBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Reset Official", "goldFont.fnt", "GJ_button_06.png", 0.56f), this, menu_selector(ServerSwitchPopup::onReset)); resetBtn->setPosition({ 82, -52 }); m->addChild(resetBtn);
        return true;
    }
    void onSave(CCObject*) {
        std::string url = m_urlInput->getString();
        while (!url.empty() && (url.back() == ' ' || url.back() == '/')) url.pop_back();
        Mod::get()->setSavedValue<std::string>("gdps_url", url); this->onClose(nullptr);
        Notification::create(url.empty() ? "Using Official GD Server" : "Switched GDPS Server!", NotificationIcon::Success)->show();
    }
    void onReset(CCObject*) { Mod::get()->setSavedValue<std::string>("gdps_url", ""); this->onClose(nullptr); Notification::create("Reset to Official GD Server!", NotificationIcon::Info)->show(); }
public:
    static ServerSwitchPopup* create() { auto r = new ServerSwitchPopup(); if (r && r->init()) { r->autorelease(); return r; } CC_SAFE_DELETE(r); return nullptr; }
};

class LootMultPopup : public geode::Popup {
protected:
    TextInput* m_mult = nullptr;
    bool init() {
        if (!Popup::init(360.0f, 200.0f)) return false;
        this->setTitle("Safe Multiplier (No Leaderboard Stats)");
        auto sz = m_mainLayer->getContentSize();
        auto l = CCLabelBMFont::create("Any Multiplier (1x+):", "bigFont.fnt"); l->setScale(0.24f); l->setPosition({ sz.width / 2 - 52, sz.height - 58 }); m_mainLayer->addChild(l);
        m_mult = TextInput::create(85.0f, "1"); m_mult->setString(std::to_string(getLootMult())); m_mult->setCommonFilter(CommonFilter::Uint); m_mult->setMaxCharCount(7); m_mult->setPosition({ sz.width / 2 + 88, sz.height - 58 }); m_mainLayer->addChild(m_mult);
        auto note = CCLabelBMFont::create("Multiplies Orbs, Keys, Diamonds, Shards & Jumps safely.", "chatFont.fnt"); note->setScale(0.55f); note->setColor({ 180, 255, 180 }); note->setPosition({ sz.width / 2, sz.height - 92 }); m_mainLayer->addChild(note);
        auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        auto saveBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Apply Multiplier", "goldFont.fnt", "GJ_button_01.png", 0.62f), this, menu_selector(LootMultPopup::onSave)); saveBtn->setPosition({ 0, -52 }); m->addChild(saveBtn);
        return true;
    }
    void onSave(CCObject*) {
        int clamped = (int)std::clamp<long long>(std::atoll(m_mult->getString().c_str()), 1, 1000000);
        Mod::get()->setSavedValue<int64_t>("loot_mult", clamped); this->onClose(nullptr);
        Notification::create(fmt::format("Safe Multiplier set to {}x!", clamped), NotificationIcon::Success)->show();
    }
public:
    static LootMultPopup* create() { auto r = new LootMultPopup(); if (r && r->init()) { r->autorelease(); return r; } CC_SAFE_DELETE(r); return nullptr; }
};

class AutoLevelPopup : public geode::Popup {
protected:
    bool init() {
        if (!Popup::init(430.0f, 235.0f)) return false;
        this->setTitle("Auto Level & Song Beat-Drop Builder");
        auto sz = m_mainLayer->getContentSize();
        auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        std::array<const char*, 10> diffs = { "Easy", "Normal", "Hard", "Harder", "Insane", "Easy Demon", "Med Demon", "Hard Demon", "Insane Demon", "Extreme Demon" };
        for (int i = 0; i < 10; ++i) {
            auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create(diffs[i], "goldFont.fnt", (i >= 5) ? "GJ_button_06.png" : "GJ_button_01.png", 0.38f), this, menu_selector(AutoLevelPopup::onPickDiff));
            btn->setTag(i); btn->setPosition({ -156.0f + (i % 5) * 78.0f, 38.0f - (i / 5) * 52.0f }); m->addChild(btn);
        }
        return true;
    }
    void onPickDiff(CCObject* sender) { int tier = static_cast<CCMenuItemSpriteExtra*>(sender)->getTag(); this->onClose(nullptr); if (auto* ed = LevelEditorLayer::get()) generateAutoLevel(ed, tier); }
public:
    static AutoLevelPopup* create() { auto r = new AutoLevelPopup(); if (r && r->init()) { r->autorelease(); return r; } CC_SAFE_DELETE(r); return nullptr; }
};

class SkinManagerPopup : public geode::Popup {
protected:
    bool init() {
        if (!Popup::init(420.0f, 255.0f)) return false;
        this->setTitle("Per-Mode Skins & Custom GIF Trail");
        auto sz = m_mainLayer->getContentSize();
        auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        std::array<const char*, 8> names = { "Cube", "Ship", "Ball", "UFO", "Wave", "Robot", "Spider", "Swing" };
        for (int i = 0; i < 8; ++i) {
            auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create(names[i], "goldFont.fnt", "GJ_button_01.png", 0.44f), this, menu_selector(SkinManagerPopup::onPickMode));
            btn->setTag(i); btn->setPosition({ -142.0f + (i % 4) * 95.0f, 56.0f - (i / 4) * 44.0f }); m->addChild(btn);
        }
        auto allBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("All Modes", "goldFont.fnt", "GJ_button_02.png", 0.48f), this, menu_selector(SkinManagerPopup::onPickAll)); allBtn->setPosition({ -118, -36 }); m->addChild(allBtn);
        auto trailBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Trail GIF", "goldFont.fnt", "GJ_button_04.png", 0.48f), this, menu_selector(SkinManagerPopup::onPickTrail)); trailBtn->setPosition({ 0, -36 }); m->addChild(trailBtn);
        auto clrTrailBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Clear Trail", "goldFont.fnt", "GJ_button_05.png", 0.48f), this, menu_selector(SkinManagerPopup::onClearTrail)); clrTrailBtn->setPosition({ 118, -36 }); m->addChild(clrTrailBtn);
        auto clrAllBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Clear All Skins", "goldFont.fnt", "GJ_button_06.png", 0.50f), this, menu_selector(SkinManagerPopup::onClearAll)); clrAllBtn->setPosition({ 0, -86 }); m->addChild(clrAllBtn);
        return true;
    }
    void onPickMode(CCObject* sender) { int m = static_cast<CCMenuItemSpriteExtra*>(sender)->getTag(); this->onClose(nullptr); pickModeSkin(m, false); }
    void onPickAll(CCObject*) { this->onClose(nullptr); pickModeSkin(0, true); }
    void onPickTrail(CCObject*) { this->onClose(nullptr); pickTrailGif(); }
    void onClearTrail(CCObject*) { s_trailSkin.clear(); Notification::create("Restored Default Trail!", NotificationIcon::Info)->show(); }
    void onClearAll(CCObject*) { clearAllCustomSkins(); Notification::create("Cleared All Custom Skins!", NotificationIcon::Info)->show(); }
public:
    static SkinManagerPopup* create() { auto r = new SkinManagerPopup(); if (r && r->init()) { r->autorelease(); return r; } CC_SAFE_DELETE(r); return nullptr; }
};
struct GarageSkinHook : Modify<GarageSkinHook, GJGarageLayer> {
    struct Fields { TextInput* sizeInput = nullptr; CCSprite* previewSprite = nullptr; CCTexture2D* lastPreviewTex = nullptr; };
    bool init() {
        if (!GJGarageLayer::init()) return false;
        auto win = CCDirector::sharedDirector()->getWinSize();
        auto szLbl = CCLabelBMFont::create("Size:", "bigFont.fnt"); szLbl->setScale(0.22f); szLbl->setPosition({ win.width - 96.0f, 82.0f }); this->addChild(szLbl, 20);
        m_fields->sizeInput = TextInput::create(46.0f, "1.0"); m_fields->sizeInput->setString(fmt::format("{:.2f}", getSkinScale())); m_fields->sizeInput->setCommonFilter(CommonFilter::Float); m_fields->sizeInput->setPosition({ win.width - 52.0f, 82.0f }); this->addChild(m_fields->sizeInput, 20);
        auto unlockLbl = CCLabelBMFont::create("Unlock All", "bigFont.fnt"); unlockLbl->setScale(0.20f); unlockLbl->setAnchorPoint({ 0.0f, 0.5f }); unlockLbl->setPosition({ 56.0f, win.height - 26.0f }); this->addChild(unlockLbl, 20);
        auto m = CCMenu::create(); m->setPosition({ 0, 0 }); this->addChild(m, 20);
        auto unlockTog = CCMenuItemToggler::createWithStandardSprites(this, menu_selector(GarageSkinHook::onToggleUnlockAll), 0.55f); unlockTog->toggle(isUnlockIconsOn()); unlockTog->setPosition({ 42.0f, win.height - 26.0f }); m->addChild(unlockTog);
        auto pickBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Skins & Trail", "goldFont.fnt", "GJ_button_01.png", 0.46f), this, menu_selector(GarageSkinHook::onOpenSkinPopup)); pickBtn->setPosition({ win.width - 68.0f, 52.0f }); m->addChild(pickBtn);
        auto clrBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Clear All", "goldFont.fnt", "GJ_button_06.png", 0.48f), this, menu_selector(GarageSkinHook::onClearGarageSkin)); clrBtn->setPosition({ win.width - 68.0f, 22.0f }); m->addChild(clrBtn);
        this->scheduleUpdate();
        return true;
    }
    void onToggleUnlockAll(CCObject*) { bool next = !isUnlockIconsOn(); Mod::get()->setSavedValue<bool>("unlock_icons", next); this->selectTab(m_iconType); Notification::create(next ? "Unlock All Icons: ON" : "Unlock All Icons: OFF", NotificationIcon::Info)->show(); }
    void setPreviewPartsVisible(bool vis) { if (!m_playerObject) return; if (auto* children = m_playerObject->getChildren()) for (auto* child : CCArrayExt<CCNode*>(children)) if (child && child != m_fields->previewSprite) child->setVisible(vis); }
    void update(float dt) {
        GJGarageLayer::update(dt);
        if (!m_playerObject) return;
        auto& asset = s_modeSkins[iconTypeToModeIndex(m_iconType)];
        if (asset.frames.empty()) {
            if (m_fields->previewSprite) { m_fields->previewSprite->removeFromParent(); m_fields->previewSprite = nullptr; m_fields->lastPreviewTex = nullptr; setPreviewPartsVisible(true); }
            return;
        }
        asset.tick(dt);
        if (auto* tex = asset.currentTex()) {
            if (!m_fields->previewSprite) { m_fields->previewSprite = CCSprite::createWithTexture(tex); m_fields->previewSprite->setZOrder(50); m_playerObject->addChild(m_fields->previewSprite); }
            else if (m_fields->lastPreviewTex != tex) { m_fields->previewSprite->setTexture(tex); auto sz = tex->getContentSize(); m_fields->previewSprite->setTextureRect({ 0, 0, sz.width, sz.height }); }
            m_fields->lastPreviewTex = tex; auto sz = tex->getContentSize(); float side = 30.0f * getSkinScale();
            m_fields->previewSprite->setScaleX(side / std::max(1.0f, sz.width)); m_fields->previewSprite->setScaleY(side / std::max(1.0f, sz.height));
            setPreviewPartsVisible(false);
        }
    }
    void saveSizeInput() { if (m_fields->sizeInput) { float s = std::atof(m_fields->sizeInput->getString().c_str()); if (s > 0.05f) Mod::get()->setSavedValue<double>("skin_scale", std::clamp(s, 0.2f, 5.0f)); } }
    void onOpenSkinPopup(CCObject*) { saveSizeInput(); SkinManagerPopup::create()->show(); }
    void onClearGarageSkin(CCObject*) { saveSizeInput(); clearAllCustomSkins(); s_trailSkin.clear(); Notification::create("Restored Default Skins & Trail!", NotificationIcon::Info)->show(); }
};

struct MenuServerBtnHook : Modify<MenuServerBtnHook, MenuLayer> {
    bool init() {
        if (!MenuLayer::init()) return false;
        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("GDPS", "goldFont.fnt", "GJ_button_03.png", 0.55f), this, menu_selector(MenuServerBtnHook::onOpenServer));
        auto m = CCMenu::create(); m->setPosition({ 45.0f, CCDirector::sharedDirector()->getWinSize().height - 25.0f }); m->addChild(btn); this->addChild(m, 20);
        return true;
    }
    void onOpenServer(CCObject*) { ServerSwitchPopup::create()->show(); }
};

static std::vector<int> extractTopColors(const asp::fs::Path& path) {
    std::vector<int> res;
    std::ifstream f(path.native(), std::ios::binary | std::ios::ate);
    if (!f.is_open()) return res;
    std::vector<unsigned char> buf(f.tellg()); f.seekg(0
, std::ios::beg);
if (!f.read(reinterpret_cast<char*>(buf.data()), buf.size())) return res;
int w = 0, h = 0, c = 0;
unsigned char* data = stbi_load_from_memory(buf.data(), (int)buf.size(), &w, &h, &c, 4);
if (!data || w <= 0 || h <= 0) return res;
std::map<int, int> counts;
for (int i = 0; i < w * h; i += std::max(1, (w * h) / 4000)) {
if (data[i * 4 + 3] >= 100) counts[(((data[i * 4] / 24) * 24) << 16) | (((data[i * 4 + 1] / 24) * 24) << 8) | ((data[i * 4 + 2] / 24) * 24)]++;
}
stbi_image_free(data);
std::vector<std::pair<int, int>> sorted(counts.begin(), counts.end());
std::sort(sorted.begin(), sorted.end(), [](auto& a, auto& b) { return a.second > b.second; });
for (size_t i = 0; i < std::min<size_t>(12, sorted.size()); ++i) res.push_back(sorted[i].first);
return res;
}class GifColorSelectPopup : public geode::Popup {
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
        auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        for (size_t i = 0; i < m_colors.size(); ++i) {
            int k = m_colors[i];
            auto sq = CCLayerColor::create({ (GLubyte)((k >> 16) & 255), (GLubyte)((k >> 8) & 255), (GLubyte)(k & 255), 255 }, 42.0f, 42.0f);
            sq->ignoreAnchorPointForPosition(false); sq->setAnchorPoint({ 0.5f, 0.5f });
            auto btn = CCMenuItemSpriteExtra::create(sq, this, menu_selector(GifColorSelectPopup::onToggleColor));
            btn->setTag((int)i); btn->setPosition({ -132.0f + (i % 6) * 53.0f, 40.0f - (i / 6) * 56.0f }); m->addChild(btn);
            auto tag = CCLabelBMFont::create("PASS", "bigFont.fnt");
            tag->setScale(0.22f); tag->setPosition({ 21.0f, 21.0f }); tag->setTag(500); sq->addChild(tag);
        }
        auto buildBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Build Color-Solid GIF", "goldFont.fnt", "GJ_button_01.png", 0.68f), this, menu_selector(GifColorSelectPopup::onBuild));
        buildBtn->setPosition({ 0, -84 }); m->addChild(buildBtn);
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
        m_cfg.solidAll = false; m_cfg.solidKeys = m_solidSelected;
        auto p = m_path; auto c = m_cfg;
        this->onClose(nullptr);
        if (auto* ed = LevelEditorLayer::get()) importGif(ed, p, c);
    }

public:
    static GifColorSelectPopup* create(const asp::fs::Path& path, GifCfg cfg, std::vector<int> colors) {
        auto r = new GifColorSelectPopup();
        if (r && r->init(path, cfg, std::move(colors))) { r->autorelease(); return r; }
        CC_SAFE_DELETE(r); return nullptr;
    }
};
class GifPopup : public geode::Popup {
protected:
    TextInput *m_w = nullptr, *m_f = nullptr, *m_s = nullptr, *m_skinSz = nullptr;
    CCMenuItemToggler *m_unl = nullptr, *m_fit = nullptr, *m_sol = nullptr, *m_ico = nullptr;

    bool init() {
        if (!Popup::init(450.0f, 295.0f)) return false;
        this->setTitle("GIF Importer, Rhythm Game, Skins & GDPS");
        auto sz = m_mainLayer->getContentSize();
        auto row = [&](const char* t, const std::string& d, float x, CommonFilter flt, TextInput*& o) {
            auto l = CCLabelBMFont::create(t, "bigFont.fnt");
            l->setScale(0.22f); l->setPosition({ sz.width / 2 + x - 28, sz.height - 54 });
            m_mainLayer->addChild(l);
            o = TextInput::create(44.0f, d); o->setString(d); o->setCommonFilter(flt);
            o->setPosition({ sz.width / 2 + x + 22, sz.height - 54 });
            m_mainLayer->addChild(o);
        };
        row("Width:", "96", -155, CommonFilter::Uint, m_w);
        row("Frames:", "0", -52, CommonFilter::Uint, m_f);
        row("Speed:", "1.0", 52, CommonFilter::Float, m_s);
        row("SkinSz:", fmt::format("{:.1f}", getSkinScale()), 155, CommonFilter::Float, m_skinSz);

        auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        auto tog = [&](const char* t, float x, float y, bool on, CCMenuItemToggler*& o) {
            o = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.48f);
            o->toggle(on); o->setPosition({ x, y }); m->addChild(o);
            auto l = CCLabelBMFont::create(t, "bigFont.fnt");
            l->setScale(0.20f); l->setAnchorPoint({ 0, 0.5f });
            l->setPosition({ sz.width / 2 + x + 13, sz.height / 2 + y });
            m_mainLayer->addChild(l);
        };
        tog("Auto-Fit", -185, 36, true, m_fit);
        tog("Unlock", -82, 36, false, m_unl);
        tog("All Solid", 12, 36, false, m_sol);
        tog("All Icons", 112, 36, isUnlockIconsOn(), m_ico);

        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.46f), this, menu_selector(GifPopup::onPick));
        btn->setPosition({ -142, -16 }); m->addChild(btn);
        auto colBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Solid by Color", "goldFont.fnt", "GJ_button_02.png", 0.46f), this, menu_selector(GifPopup::onPickColor));
        colBtn->setPosition({ 0, -16 }); m->addChild(colBtn);
        auto autoLvlBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Auto Level", "goldFont.fnt", "GJ_button_05.png", 0.46f), this, menu_selector(GifPopup::onAutoLevel));
        autoLvlBtn->setPosition({ 142, -16 }); m->addChild(autoLvlBtn);

        auto rhythmBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Rhythm Level", "goldFont.fnt", "GJ_button_02.png", 0.46f), this, menu_selector(GifPopup::onBuildRhythm));
        rhythmBtn->setPosition({ 0, -60 }); m->addChild(rhythmBtn);

        auto skinBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Skins & Trail", "goldFont.fnt", "GJ_button_04.png", 0.44f), this, menu_selector(GifPopup::onOpenSkins));
        skinBtn->setPosition({ -155, -104 }); m->addChild(skinBtn);
        auto clearBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Clear Skins", "goldFont.fnt", "GJ_button_06.png", 0.44f), this, menu_selector(GifPopup::onClearSkin));
        clearBtn->setPosition({ -52, -104 }); m->addChild(clearBtn);
        auto multBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Safe Multi", "goldFont.fnt", "GJ_button_05.png", 0.44f), this, menu_selector(GifPopup::onLootMult));
        multBtn->setPosition({ 52, -104 }); m->addChild(multBtn);
        auto srvBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Servers", "goldFont.fnt", "GJ_button_03.png", 0.44f), this, menu_selector(GifPopup::onServerSwitch));
        srvBtn->setPosition({ 155, -104 }); m->addChild(srvBtn);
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
    void onBuildRhythm(CCObject*) {
        readCfg(); this->onClose(nullptr);
        async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, {}), [](auto res) {
            if (res.isOk()) if (auto opt = res.unwrap()) if (auto* ed = LevelEditorLayer::get()) buildRhythmLevel(ed, opt.value(), 2);
        });
    }
    void onServerSwitch(CCObject*) { readCfg(); this->onClose(nullptr); ServerSwitchPopup::create()->show(); }
    void onLootMult(CCObject*) { readCfg(); this->onClose(nullptr); LootMultPopup::create()->show(); }
    void onOpenSkins(CCObject*) { readCfg(); this->onClose(nullptr); SkinManagerPopup::create()->show(); }
    void onClearSkin(CCObject*) {
        readCfg(); clearAllCustomSkins(); s_trailSkin.clear();
        Notification::create("Restored Normal Skins & Trail!", NotificationIcon::Info)->show();
    }

    void onPick(CCObject*) {
        GifCfg cfg = readCfg(); this->onClose(nullptr);
        async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, {}), [cfg](auto res) {
            if (res.isOk()) if (auto opt = res.unwrap()) if (auto* ed = LevelEditorLayer::get()) importGif(ed, opt.value(), cfg);
        });
    }

    void onPickColor(CCObject*) {
        GifCfg cfg = readCfg(); this->onClose(nullptr);
        async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, {}), [cfg](auto res) {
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
        CC_SAFE_DELETE(r); return nullptr;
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
    for (int i = 0; i < w * h; i += std::max(1, (w * h) / 4000)) {
        if (data[i * 4 + 3] >= 100) {
            counts[(((data[i * 4] / 24) * 24) << 16) | (((data[i * 4 + 1] / 24) * 24) << 8) | ((data[i * 4 + 2] / 24) * 24)]++;
        }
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
        auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        for (size_t i = 0; i < m_colors.size(); ++i) {
            int k = m_colors[i];
            auto sq = CCLayerColor::create({ (GLubyte)((k >> 16) & 255), (GLubyte)((k >> 8) & 255), (GLubyte)(k & 255), 255 }, 42.0f, 42.0f);
            sq->ignoreAnchorPointForPosition(false); sq->setAnchorPoint({ 0.5f, 0.5f });
            auto btn = CCMenuItemSpriteExtra::create(sq, this, menu_selector(GifColorSelectPopup::onToggleColor));
            btn->setTag((int)i); btn->setPosition({ -132.0f + (i % 6) * 53.0f, 40.0f - (i / 6) * 56.0f }); m->addChild(btn);
            auto tag = CCLabelBMFont::create("PASS", "bigFont.fnt");
            tag->setScale(0.22f); tag->setPosition({ 21.0f, 21.0f }); tag->setTag(500); sq->addChild(tag);
        }
        auto buildBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Build Color-Solid GIF", "goldFont.fnt", "GJ_button_01.png", 0.68f), this, menu_selector(GifColorSelectPopup::onBuild));
        buildBtn->setPosition({ 0, -84 }); m->addChild(buildBtn);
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
        m_cfg.solidAll = false; m_cfg.solidKeys = m_solidSelected;
        auto p = m_path; auto c = m_cfg;
        this->onClose(nullptr);
        if (auto* ed = LevelEditorLayer::get()) importGif(ed, p, c);
    }

public:
    static GifColorSelectPopup* create(const asp::fs::Path& path, GifCfg cfg, std::vector<int> colors) {
        auto r = new GifColorSelectPopup();
        if (r && r->init(path, cfg, std::move(colors))) { r->autorelease(); return r; }
        CC_SAFE_DELETE(r); return nullptr;
    }
};
class GifPopup : public geode::Popup {
protected:
    TextInput *m_w = nullptr, *m_f = nullptr, *m_s = nullptr, *m_skinSz = nullptr;
    CCMenuItemToggler *m_unl = nullptr, *m_fit = nullptr, *m_sol = nullptr, *m_ico = nullptr;

    bool init() {
        if (!Popup::init(450.0f, 295.0f)) return false;
        this->setTitle("GIF Importer, 3D Rigged Models, Skins & GDPS");
        auto sz = m_mainLayer->getContentSize();
        auto row = [&](const char* t, const std::string& d, float x, CommonFilter flt, TextInput*& o) {
            auto l = CCLabelBMFont::create(t, "bigFont.fnt");
            l->setScale(0.22f); l->setPosition({ sz.width / 2 + x - 28, sz.height - 54 });
            m_mainLayer->addChild(l);
            o = TextInput::create(44.0f, d); o->setString(d); o->setCommonFilter(flt);
            o->setPosition({ sz.width / 2 + x + 22, sz.height - 54 });
            m_mainLayer->addChild(o);
        };
        row("Width:", "96", -155, CommonFilter::Uint, m_w);
        row("Frames:", "0", -52, CommonFilter::Uint, m_f);
        row("Speed:", "1.0", 52, CommonFilter::Float, m_s);
        row("SkinSz:", fmt::format("{:.1f}", getSkinScale()), 155, CommonFilter::Float, m_skinSz);

        auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        auto tog = [&](const char* t, float x, float y, bool on, CCMenuItemToggler*& o) {
            o = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.48f);
            o->toggle(on); o->setPosition({ x, y }); m->addChild(o);
            auto l = CCLabelBMFont::create(t, "bigFont.fnt");
            l->setScale(0.20f); l->setAnchorPoint({ 0, 0.5f });
            l->setPosition({ sz.width / 2 + x + 13, sz.height / 2 + y });
            m_mainLayer->addChild(l);
        };
        tog("Auto-Fit", -185, 36, true, m_fit);
        tog("Unlock", -82, 36, false, m_unl);
        tog("All Solid", 12, 36, false, m_sol);
        tog("All Icons", 112, 36, isUnlockIconsOn(), m_ico);

        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.46f), this, menu_selector(GifPopup::onPick));
        btn->setPosition({ -142, -16 }); m->addChild(btn);
        auto colBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Solid by Color", "goldFont.fnt", "GJ_button_02.png", 0.46f), this, menu_selector(GifPopup::onPickColor));
        colBtn->setPosition({ 0, -16 }); m->addChild(colBtn);
        auto autoLvlBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Auto Level", "goldFont.fnt", "GJ_button_05.png", 0.46f), this, menu_selector(GifPopup::onAutoLevel));
        autoLvlBtn->setPosition({ 142, -16 }); m->addChild(autoLvlBtn);

        auto modelBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("3D Model (Rig)", "goldFont.fnt", "GJ_button_02.png", 0.46f), this, menu_selector(GifPopup::onImport3D));
        modelBtn->setPosition({ 0, -60 }); m->addChild(modelBtn);

        auto skinBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Skins & Trail", "goldFont.fnt", "GJ_button_04.png", 0.44f), this, menu_selector(GifPopup::onOpenSkins));
        skinBtn->setPosition({ -155, -104 }); m->addChild(skinBtn);
        auto clearBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Clear Skins", "goldFont.fnt", "GJ_button_06.png", 0.44f), this, menu_selector(GifPopup::onClearSkin));
        clearBtn->setPosition({ -52, -104 }); m->addChild(clearBtn);
        auto multBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Safe Multi", "goldFont.fnt", "GJ_button_05.png", 0.44f), this, menu_selector(GifPopup::onLootMult));
        multBtn->setPosition({ 52, -104 }); m->addChild(multBtn);
        auto srvBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Servers", "goldFont.fnt", "GJ_button_03.png", 0.44f), this, menu_selector(GifPopup::onServerSwitch));
        srvBtn->setPosition({ 155, -104 }); m->addChild(srvBtn);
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
    void onImport3D(CCObject*) {
        bool autoFit = readCfg().fit; this->onClose(nullptr);
        async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, {}), [autoFit](auto res) {
            if (res.isOk()) if (auto opt = res.unwrap()) if (auto* ed = LevelEditorLayer::get()) import3DModel(ed, opt.value(), autoFit);
        });
    }
    void onServerSwitch(CCObject*) { readCfg(); this->onClose(nullptr); ServerSwitchPopup::create()->show(); }
    void onLootMult(CCObject*) { readCfg(); this->onClose(nullptr); LootMultPopup::create()->show(); }
    void onOpenSkins(CCObject*) { readCfg(); this->onClose(nullptr); SkinManagerPopup::create()->show(); }
    void onClearSkin(CCObject*) {
        readCfg(); clearAllCustomSkins(); s_trailSkin.clear();
        Notification::create("Restored Normal Skins & Trail!", NotificationIcon::Info)->show();
    }

    void onPick(CCObject*) {
        GifCfg cfg = readCfg(); this->onClose(nullptr);
        async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, {}), [cfg](auto res) {
            if (res.isOk()) if (auto opt = res.unwrap()) if (auto* ed = LevelEditorLayer::get()) importGif(ed, opt.value(), cfg);
        });
    }

    void onPickColor(CCObject*) {
        GifCfg cfg = readCfg(); this->onClose(nullptr);
        async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, {}), [cfg](auto res) {
            if (res.isOk()) if (auto opt = res.unwrap()) {
                auto cols = extractTopColors(opt.value());
                if (cols.empty()) { if (auto* ed = LevelEditorLayer::get()) importGif(ed, opt.value(), cfg); }
                else GifColorSelectPopup::create(opt.value(), cfg, cols)->show();
            }
        });
    }

public:
    static GifPopup* create() {
        auto r = new GifPopup();
        if (r && r->init()) { r->autorelease(); return r; }
        CC_SAFE_DELETE(r); return nullptr;
    }
};

struct GifEditorUI : Modify<GifEditorUI, EditorUI> {
    bool init(LevelEditorLayer* ed) {
        if (!EditorUI::init(ed)) return false;
        auto btn = CCMenuItemSpriteExtra::create(
            CircleButtonSprite::createWithSpriteFrameName("GJ_plusBtn_001.png", 0.85f, CircleBaseColor::Green, CircleBaseSize::Small),
            this, menu_selector(GifEditorUI::onBtn)
        );
        auto m = CCMenu::create();
        m->setPosition({ 185.0f, CCDirector::sharedDirector()->getWinSize().height - 25.0f });
        m->addChild(btn);
        this->addChild(m, 10);
        return true;
    }
    void onBtn(CCObject*) { GifPopup::create()->show(); }
};
else GifColorSelectPopup::create(opt.value(), cfg, cols)->show();
}
});
}
public:
static GifPopup* create() { auto r = new GifPopup(); if (r && r->init()) { r->autorelease(); return r; } CC_SAFE_DELETE(r); return nullptr; }
};
struct GifEditorUI : Modify<GifEditorUI, EditorUI> {
bool init(LevelEditorLayer* ed) {
if (!EditorUI::init(ed)) return false;
auto btn = CCMenuItemSpriteExtra::create(CircleButtonSprite::createWithSpriteFrameName("GJ_plusBtn_001.png", 0.85f, CircleBaseColor::Green, CircleBaseSize::Small), this, menu_selector(GifEditorUI::onBtn));
auto m = CCMenu::create(); m->setPosition({ 185.0f, CCDirector::sharedDirector()->getWinSize().height - 25.0f }); m->addChild(btn); this->addChild(m, 10);
return true;
}
void onBtn(CCObject*) { GifPopup::create()->show(); }
};
