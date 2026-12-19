#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/GJGarageLayer.hpp>
#include <Geode/modify/GameManager.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/file.hpp>
#include <algorithm>
#include <cmath>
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
    float delay = 0.06f;
};

static std::vector<SkinFrame> s_skinFrames;
static int s_skinIdx = 0;
static float s_skinTimer = 0.0f;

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
            float rawSec = (dly && dly[i] > 0) ? (dly[i] / 1000.0f) : 0.06f;
            sf.delay = std::clamp(rawSec, 0.015f, 1.5f);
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
                Notification::create("Custom Skin Applied to All Modes!", NotificationIcon::Success)->show();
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
        float rawSec = (dly && dly[i] > 0) ? (dly[i] / 1000.0f) : 0.06f;
        float delay = std::clamp(rawSec / std::max(0.1f, cfg.spd), 0.01f, 2.0f);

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

struct ForcedIconUnlockHook : Modify<ForcedIconUnlockHook, GameManager> {
    bool isIconUnlocked(int id, IconType type) { return true; }
    bool isColorUnlocked(int id, UnlockType type) { return true; }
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
        if (m_birdDome) m_birdDome->setVisible(vis);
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
        if (s_skinFrames.size() > 1) {
            s_skinTimer += dt;
            float curDelay = s_skinFrames[s_skinIdx % s_skinFrames.size()].delay;
            if (s_skinTimer >= curDelay) {
                s_skinTimer = 0.0f;
                s_skinIdx = (s_skinIdx + 1) % (int)s_skinFrames.size();
            }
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
        float maxSide = std::max(1.0f, std::max(sz.width, sz.height));
        m_fields->skinSprite->setScale(30.0f / maxSide);
        m_fields->skinSprite->setFlipX(this->isFlipX());
        setDefaultPartsVisible(false);
    }
};
struct GarageSkinHook : Modify<GarageSkinHook, GJGarageLayer> {
    bool init() {
        if (!GJGarageLayer::init()) return false;
        auto win = CCDirector::sharedDirector()->getWinSize();
        auto m = CCMenu::create();
        m->setPosition({ 0, 0 });
        this->addChild(m, 20);

        auto pickBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Custom Skin", "goldFont.fnt", "GJ_button_01.png", 0.52f),
            this, menu_selector(GarageSkinHook::onPickGarageSkin)
        );
        pickBtn->setPosition({ win.width - 68.0f, 52.0f });
        m->addChild(pickBtn);

        auto clrBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Clear Skin", "goldFont.fnt", "GJ_button_06.png", 0.52f),
            this, menu_selector(GarageSkinHook::onClearGarageSkin)
        );
        clrBtn->setPosition({ win.width - 68.0f, 22.0f });
        m->addChild(clrBtn);
        return true;
    }

    void onPickGarageSkin(CCObject*) {
        openSkinPicker();
    }

    void onClearGarageSkin(CCObject*) {
        clearCustomSkin();
        Notification::create("Restored Default Icon!", NotificationIcon::Info)->show();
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
    TextInput *m_w = nullptr, *m_f = nullptr, *m_s = nullptr;
    CCMenuItemToggler *m_unl = nullptr, *m_fit = nullptr, *m_sol = nullptr;

    bool init() {
        if (!Popup::init(420.0f, 250.0f)) return false;
        this->setTitle("GIF Importer & Custom Player Skin");
        auto sz = m_mainLayer->getContentSize();

        auto row = [&](const char* t, const char* d, float x, CommonFilter flt, TextInput*& o) {
            auto l = CCLabelBMFont::create(t, "bigFont.fnt");
            l->setScale(0.25f);
            l->setPosition({ sz.width / 2 + x - 32, sz.height - 56 });
            m_mainLayer->addChild(l);
            o = TextInput::create(52.0f, d);
            o->setString(d);
            o->setCommonFilter(flt);
            o->setPosition({ sz.width / 2 + x + 26, sz.height - 56 });
            m_mainLayer->addChild(o);
        };
        row("Width:", "96", -130, CommonFilter::Uint, m_w);
        row("Frames:", "20", -5, CommonFilter::Uint, m_f);
        row("Speed:", "1.0", 122, CommonFilter::Float, m_s);

        auto m = CCMenu::create();
        m->setPosition({ sz.width / 2, sz.height / 2 });
        m_mainLayer->addChild(m);

        auto tog = [&](const char* t, float x, float y, bool on, CCMenuItemToggler*& o) {
            o = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.50f);
            o->toggle(on);
            o->setPosition({ x, y });
            m->addChild(o);
            auto l = CCLabelBMFont::create(t, "bigFont.fnt");
            l->setScale(0.21f);
            l->setAnchorPoint({ 0, 0.5f });
            l->setPosition({ sz.width / 2 + x + 13, sz.height / 2 + y });
            m_mainLayer->addChild(l);
        };
        tog("Auto-Fit", -180, 20, true, m_fit);
        tog("Unlock", -55, 20, false, m_unl);
        tog("All Solid", 65, 20, false, m_sol);

        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.56f), this, menu_selector(GifPopup::onPick));
        btn->setPosition({ -92, -32 }); m->addChild(btn);

        auto colBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Solid by Color", "goldFont.fnt", "GJ_button_02.png", 0.56f), this, menu_selector(GifPopup::onPickColor));
        colBtn->setPosition({ 94, -32 }); m->addChild(colBtn);

        auto skinBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Custom Skin", "goldFont.fnt", "GJ_button_04.png", 0.54f), this, menu_selector(GifPopup::onPickSkin));
        skinBtn->setPosition({ -85, -84 }); m->addChild(skinBtn);

        auto clearBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Clear Skin", "goldFont.fnt", "GJ_button_06.png", 0.54f), this, menu_selector(GifPopup::onClearSkin));
        clearBtn->setPosition({ 88, -84 }); m->addChild(clearBtn);
        return true;
    }

    GifCfg readCfg() {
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

    void onPickSkin(CCObject*) {
        this->onClose(nullptr);
        openSkinPicker();
    }

    void onClearSkin(CCObject*) {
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
                    GifSoftColorPopup::create(opt.value(), cfg, cols)->show();
                }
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
        auto m = CCMenu::create();
        m->setPosition({ 185.0f, CCDirector::sharedDirector()->getWinSize().height - 25.0f });
        m->addChild(btn);
        this->addChild(m, 10);
        return true;
    }
    void onBtn(CCObject*) { GifPopup::create()->show(); }
};
