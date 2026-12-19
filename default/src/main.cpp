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
#include <set>
#include <string>
#include <vector>

using namespace geode::prelude;

struct GifCfg {
    int w = 96, f = 20;
    float spd = 1.0f;
    bool unl = false, fit = true, solidAll = false;
    std::set<int> solidKeys;
};

struct SkinFrame {
    CCTexture2D* tex = nullptr;
    float delay = 0.12f;
};

static std::vector<SkinFrame> s_skinFrames;
static int s_skinIdx = 0;
static float s_skinTimer = 0.0f;
static unsigned int s_lastTickFrame = 0;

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

static void tickSkinAnimation(float dt) {
    if (s_skinFrames.size() <= 1) return;
    unsigned int curFrame = CCDirector::sharedDirector()->getTotalFrames();
    if (curFrame == s_lastTickFrame) return;
    s_lastTickFrame = curFrame;

    s_skinTimer += std::min(dt, 0.1f);
    float curDelay = s_skinFrames[s_skinIdx % s_skinFrames.size()].delay;
    if (s_skinTimer >= curDelay) {
        s_skinTimer -= curDelay;
        if (s_skinTimer > curDelay) s_skinTimer = 0.0f;
        s_skinIdx = (s_skinIdx + 1) % (int)s_skinFrames.size();
    }
}

static void clearCustomSkin() {
    for (auto& sf : s_skinFrames) {
        if (sf.tex) sf.tex->release();
    }
    s_skinFrames.clear();
    s_skinIdx = 0;
    s_skinTimer = 0.0f;
}

static bool loadCustomSkin(const asp::fs::Path& path) {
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

    clearCustomSkin();
    int maxF = std::min(n, 80);
    size_t stride = (size_t)w * h * 4;
    for (int i = 0; i < maxF; ++i) {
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
            s_skinFrames.push_back(sf);
        } else {
            delete tex;
        }
    }
    if (dly) stbi_image_free(dly);
    stbi_image_free(data);
    return !s_skinFrames.empty();
}

static void openSkinPicker() {
    utils::file::FilePickOptions opts;
    async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [](auto res) {
        if (res.isOk()) if (auto opt = res.unwrap()) {
            if (loadCustomSkin(opt.value())) {
                Notification::create("Custom Skin Applied!", NotificationIcon::Success)->show();
            } else {
                Notification::create("Could not load image or GIF.", NotificationIcon::Error)->show();
            }
        }
    });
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
    int totF = cfg.unl ? n : std::min(n, std::clamp(cfg.f, 1, 30));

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
            size_t schemePos = custom.find("://");
            size_t pathPos = custom.find('/', schemePos + 3);
            if (pathPos == std::string::npos) {
                custom += "/database";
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
        int lastFrame = -1;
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
        if (s_skinFrames.empty()) {
            if (m_fields->skinSprite) {
                m_fields->skinSprite->removeFromParent();
                m_fields->skinSprite = nullptr;
                m_fields->lastFrame = -1;
                setDefaultPartsVisible(true);
            }
            return;
        }
        auto* pl = PlayLayer::get();
        if (!pl || this == pl->m_player1) {
            tickSkinAnimation(dt);
        }
        int idx = s_skinIdx % (int)s_skinFrames.size();
        auto* tex = s_skinFrames[idx].tex;
        if (!tex) return;

        if (!m_fields->skinSprite) {
            m_fields->skinSprite = CCSprite::createWithTexture(tex);
            m_fields->skinSprite->setZOrder(50);
            this->addChild(m_fields->skinSprite);
        } else if (m_fields->lastFrame != idx) {
            m_fields->skinSprite->setTexture(tex);
            auto sz = tex->getContentSize();
            m_fields->skinSprite->setTextureRect({ 0, 0, sz.width, sz.height });
        }
        m_fields->lastFrame = idx;

        auto sz = tex->getContentSize();
        float blockSide = 30.0f * getSkinScale();
        m_fields->skinSprite->setScaleX(blockSide / std::max(1.0f, sz.width));
        m_fields->skinSprite->setScaleY(blockSide / std::max(1.0f, sz.height));
        m_fields->skinSprite->setFlipX(this->isFlipX());
        m_fields->skinSprite->setFlipY(this->isFlipY());
        setDefaultPartsVisible(false);
    }
};

class ServerSwitchPopup : public geode::Popup {
protected:
    TextInput* m_urlInput = nullptr;

    bool init() {
        if (!Popup::init(380.0f, 195.0f)) return false;
        this->setTitle("GDPS / Server Switcher");
        auto sz = m_mainLayer->getContentSize();

        auto lbl = CCLabelBMFont::create("Server URL (auto-adds /database):", "bigFont.fnt");
        lbl->setScale(0.22f);
        lbl->setPosition({ sz.width / 2, sz.height - 52 });
        m_mainLayer->addChild(lbl);

        m_urlInput = TextInput::create(320.0f, "https://your-gdps.com");
        m_urlInput->setString(getCustomServerUrl());
        m_urlInput->setCommonFilter(CommonFilter::Any);
        m_urlInput->setPosition({ sz.width / 2, sz.height - 84 });
        m_mainLayer->addChild(m_urlInput);

        auto m = CCMenu::create();
        m->setPosition({ sz.width / 2, sz.height / 2 });
        m_mainLayer->addChild(m);

        auto saveBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Save Server", "goldFont.fnt", "GJ_button_01.png", 0.56f),
            this, menu_selector(ServerSwitchPopup::onSave)
        );
        saveBtn->setPosition({ -82, -52 });
        m->addChild(saveBtn);

        auto resetBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Reset Official", "goldFont.fnt", "GJ_button_06.png", 0.56f),
            this, menu_selector(ServerSwitchPopup::onReset)
        );
        resetBtn->setPosition({ 82, -52 });
        m->addChild(resetBtn);
        return true;
    }

    void onSave(CCObject*) {
        std::string url = m_urlInput->getString();
        while (!url.empty() && (url.back() == ' ' || url.back() == '/')) url.pop_back();
        Mod::get()->setSavedValue<std::string>("gdps_url", url);
        this->onClose(nullptr);
        Notification::create(url.empty() ? "Using Official GD Server" : "Switched GDPS Server!", NotificationIcon::Success)->show();
    }

    void onReset(CCObject*) {
        Mod::get()->setSavedValue<std::string>("gdps_url", "");
        this->onClose(nullptr);
        Notification::create("Reset to Official GD Server!", NotificationIcon::Info)->show();
    }

public:
    static ServerSwitchPopup* create() {
        auto r = new ServerSwitchPopup();
        if (r && r->init()) { r->autorelease(); return r; }
        CC_SAFE_DELETE(r);
        return nullptr;
    }
};

class LootMultPopup : public geode::Popup {
protected:
    TextInput* m_mult = nullptr;

    bool init() {
        if (!Popup::init(360.0f, 200.0f)) return false;
        this->setTitle("Safe Multiplier (No Leaderboard Stats)");
        auto sz = m_mainLayer->getContentSize();

        auto l = CCLabelBMFont::create("Any Multiplier (1x+):", "bigFont.fnt");
        l->setScale(0.24f);
        l->setPosition({ sz.width / 2 - 52, sz.height - 58 });
        m_mainLayer->addChild(l);

        m_mult = TextInput::create(85.0f, "1");
        m_mult->setString(std::to_string(getLootMult()));
        m_mult->setCommonFilter(CommonFilter::Uint);
        m_mult->setMaxCharCount(7);
        m_mult->setPosition({ sz.width / 2 + 88, sz.height - 58 });
        m_mainLayer->addChild(m_mult);

        auto note = CCLabelBMFont::create("Gives & multiplies Orbs, Keys, Diamonds, Shards, Jumps & Attempts on any level.", "chatFont.fnt");
        note->setScale(0.50f);
        note->setColor({ 180, 255, 180 });
        note->setPosition({ sz.width / 2, sz.height - 92 });
        m_mainLayer->addChild(note);

        auto m = CCMenu::create();
        m->setPosition({ sz.width / 2, sz.height / 2 });
        m_mainLayer->addChild(m);

        auto saveBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Apply Multiplier", "goldFont.fnt", "GJ_button_01.png", 0.62f),
            this, menu_selector(LootMultPopup::onSave)
        );
        saveBtn->setPosition({ 0, -52 });
        m->addChild(saveBtn);
        return true;
    }

    void onSave(CCObject*) {
        long long val = std::atoll(m_mult->getString().c_str());
        int clamped = (int)std::clamp<long long>(val, 1, 1000000);
        Mod::get()->setSavedValue<int64_t>("loot_mult", clamped);
        this->onClose(nullptr);
        Notification::create(fmt::format("Safe Multiplier set to {}x!", clamped), NotificationIcon::Success)->show();
    }

public:
    static LootMultPopup* create() {
        auto r = new LootMultPopup();
        if (r && r->init()) { r->autorelease(); return r; }
        CC_SAFE_DELETE(r);
        return nullptr;
    }
};
struct GarageSkinHook : Modify<GarageSkinHook, GJGarageLayer> {
    struct Fields {
        TextInput* sizeInput = nullptr;
        CCSprite* previewSprite = nullptr;
        int lastPreviewFrame = -1;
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
            ButtonSprite::create("Custom Skin", "goldFont.fnt", "GJ_button_01.png", 0.50f),
            this, menu_selector(GarageSkinHook::onPickGarageSkin)
        );
        pickBtn->setPosition({ win.width - 68.0f, 52.0f });
        m->addChild(pickBtn);

        auto clrBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Clear Skin", "goldFont.fnt", "GJ_button_06.png", 0.50f),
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
        if (s_skinFrames.empty()) {
            if (m_fields->previewSprite) {
                m_fields->previewSprite->removeFromParent();
                m_fields->previewSprite = nullptr;
                m_fields->lastPreviewFrame = -1;
                setPreviewPartsVisible(true);
            }
            return;
        }
        tickSkinAnimation(dt);
        int idx = s_skinIdx % (int)s_skinFrames.size();
        auto* tex = s_skinFrames[idx].tex;
        if (!tex) return;

        if (!m_fields->previewSprite) {
            m_fields->previewSprite = CCSprite::createWithTexture(tex);
            m_fields->previewSprite->setZOrder(50);
            m_playerObject->addChild(m_fields->previewSprite);
        } else if (m_fields->lastPreviewFrame != idx) {
            m_fields->previewSprite->setTexture(tex);
            auto sz = tex->getContentSize();
            m_fields->previewSprite->setTextureRect({ 0, 0, sz.width, sz.height });
        }
        m_fields->lastPreviewFrame = idx;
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

    void onPickGarageSkin(CCObject*) {
        saveSizeInput();
        openSkinPicker();
    }

    void onClearGarageSkin(CCObject*) {
        saveSizeInput();
        clearCustomSkin();
        Notification::create("Restored Default Icon!", NotificationIcon::Info)->show();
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
        if (!Popup::init(445.0f, 260.0f)) return false;
        this->setTitle("GIF Importer, Skin, Multiplier & GDPS");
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
        row("Frames:", "20", -52, CommonFilter::Uint, m_f);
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

        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.54f), this, menu_selector(GifPopup::onPick));
        btn->setPosition({ -94, -30 }); m->addChild(btn);

        auto colBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Solid by Color", "goldFont.fnt", "GJ_button_02.png", 0.54f), this, menu_selector(GifPopup::onPickColor));
        colBtn->setPosition({ 94, -30 }); m->addChild(colBtn);

        auto skinBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Custom Skin", "goldFont.fnt", "GJ_button_04.png", 0.44f), this, menu_selector(GifPopup::onPickSkin));
        skinBtn->setPosition({ -155, -86 }); m->addChild(skinBtn);

        auto clearBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Clear Skin", "goldFont.fnt", "GJ_button_06.png", 0.44f), this, menu_selector(GifPopup::onClearSkin));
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
        cfg.f = cfg.unl ? (f >= 1 ? f : 100) : (f >= 1 && f <= 30 ? f : 20);
        cfg.spd = (s > 0.05f) ? s : 1.0f;
        return cfg;
    }

    void onServerSwitch(CCObject*) { readCfg(); this->onClose(nullptr); ServerSwitchPopup::create()->show(); }
    void onLootMult(CCObject*) { readCfg(); this->onClose(nullptr); LootMultPopup::create()->show(); }
    void onPickSkin(CCObject*) { readCfg(); this->onClose(nullptr); openSkinPicker(); }
    void onClearSkin(CCObject*) {
        readCfg();
        clearCustomSkin();
        Notification::create("Restored Normal Icon!", NotificationIcon::Info)->show();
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
