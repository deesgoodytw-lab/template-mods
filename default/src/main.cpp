#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include <Geode/Geode.hpp>
#include <Geode/modify/CCHttpClient.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/file.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <string>
#include <vector>

using namespace geode::prelude;

struct GifCfg { int w = 96, f = 20; float spd = 1.0f; bool unl = false, fit = true; };

static bool sameCol(const unsigned char* a, const unsigned char* b) {
    return std::abs((int)a[0] - b[0]) <= 14 && std::abs((int)a[1] - b[1]) <= 14 && std::abs((int)a[2] - b[2]) <= 14;
}

static int getChan(unsigned char r, unsigned char g, unsigned char b, std::map<int, int>& pal, int& nc, std::string& ts) {
    int qr = (r / 12) * 12, qg = (g / 12) * 12, qb = (b / 12) * 12;
    int k = (qr << 16) | (qg << 8) | qb;
    auto it = pal.find(k);
    if (it != pal.end()) return it->second;
    if (nc <= 990) {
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
    std::string lvl;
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
                int ch = getChan(row[x * 4], row[x * 4 + 1], row[x * 4 + 2], pal, nc, lvl);
                lvl += fmt::format(
                    "1,917,2,{:.2f},3,{:.2f},21,{},22,{},128,{:.3f},129,{:.3f}{};",
                    210.0f + (x + (run - 1) * 0.5f) * st,
                    135.0f + (outH - 1 - y) * st,
                    ch, ch,
                    s9 * run * 1.03f,
                    s9 * 1.04f,
                    (totF > 1) ? fmt::format(",57,{}", fg) : ""
                );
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
static void placeModePortal(LevelEditorLayer* ed) {
    if (!ed) return;
    float px = 300.0f, py = 165.0f;
    if (ed->m_objectLayer) {
        auto win = CCDirector::sharedDirector()->getWinSize();
        auto center = ed->m_objectLayer->convertToNodeSpace({ win.width * 0.5f, win.height * 0.5f });
        px = std::max(120.0f, std::round(center.x / 30.0f) * 30.0f + 15.0f);
        py = std::max(135.0f, std::round(center.y / 30.0f) * 30.0f + 15.0f);
    }
    std::string pStr = fmt::format(
        "1,899,2,0,3,345,7,0,8,245,9,255,10,0,23,995;"
        "1,1268,2,{:.1f},3,{:.1f},51,995,63,0,87,1;"
        "1,1708,2,{:.1f},3,{:.1f},21,995,22,995,32,1.35,57,995;"
        "1,1707,2,{:.1f},3,{:.1f},21,995,22,995,32,1.15,57,995;",
        px, py, px, py, px, py
    );
    ed->createObjectsFromString(pStr, true, true);
    ed->updateOptions();
    Notification::create("Placed Platformer <-> Classic Portal!", NotificationIcon::Success)->show();
}

struct ModePortalHook : Modify<ModePortalHook, PlayLayer> {
    struct Fields {
        std::vector<CCPoint> portals;
        bool insidePortal = false;
    };

    bool init(GJGameLevel* lvl, bool dontCreateObjects) {
        if (!PlayLayer::init(lvl, dontCreateObjects)) return false;
        m_fields->portals.clear();
        m_fields->insidePortal = false;
        if (m_objects) {
            for (auto* obj : CCArrayExt<GameObject*>(m_objects)) {
                if (auto* eff = typeinfo_cast<EffectGameObject*>(obj)) {
                    if (eff->m_objectID == 1268 && eff->m_targetGroupID == 995) {
                        m_fields->portals.push_back(eff->getPosition());
                    }
                }
            }
        }
        return true;
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
        if (m_fields->portals.empty() || !m_player1) return;
        auto pPos = m_player1->getPosition();
        bool touchingAny = false;
        for (auto const& pt : m_fields->portals) {
            if (std::abs(pPos.x - pt.x) < 28.0f && std::abs(pPos.y - pt.y) < 52.0f) {
                touchingAny = true;
                if (!m_fields->insidePortal) {
                    m_fields->insidePortal = true;
                    bool nextPlat = !m_isPlatformer;
                    m_isPlatformer = nextPlat;
                    m_player1->m_isPlatformer = nextPlat;
                    m_player1->togglePlatformerMode(nextPlat);
                    if (m_player2) {
                        m_player2->m_isPlatformer = nextPlat;
                        m_player2->togglePlatformerMode(nextPlat);
                    }
                    if (m_uiLayer) m_uiLayer->togglePlatformerMode(nextPlat);
                }
                break;
            }
        }
        if (!touchingAny) m_fields->insidePortal = false;
    }
};

class ToolsPopup : public geode::Popup {
protected:
    TextInput* m_url = nullptr;
    bool init() {
        if (!Popup::init(370.0f, 210.0f)) return false;
        this->setTitle("Level Transfer & GDPS Switcher");
        auto sz = m_mainLayer->getContentSize();
        m_url = TextInput::create(310.0f, "GDPS URL (include /database if needed)");
        m_url->setCommonFilter(CommonFilter::Any);
        m_url->setMaxCharCount(160);
        m_url->setString(Mod::get()->getSavedValue<std::string>("gdps_url", ""));
        m_url->setPosition({ sz.width / 2, sz.height - 55 });
        m_mainLayer->addChild(m_url);

        auto m = CCMenu::create();
        m->setPosition({ sz.width / 2, sz.height / 2 });
        m_mainLayer->addChild(m);

        auto addBtn = [&](const char* t, const char* bg, float x, float y, SEL_MenuHandler cb) {
            auto b = CCMenuItemSpriteExtra::create(ButtonSprite::create(t, "goldFont.fnt", bg, 0.58f), this, cb);
            b->setPosition({ x, y }); m->addChild(b);
        };
        addBtn("Save Server", "GJ_button_01.png", -82, 0, menu_selector(ToolsPopup::onSaveUrl));
        addBtn("Reset GD", "GJ_button_06.png", 82, 0, menu_selector(ToolsPopup::onResetUrl));
        addBtn("Export Level", "GJ_button_04.png", -82, -56, menu_selector(ToolsPopup::onExport));
        addBtn("Import Level", "GJ_button_02.png", 82, -56, menu_selector(ToolsPopup::onImport));
        return true;
    }
    void onSaveUrl(CCObject*) {
        std::string u = m_url->getString();
        while (!u.empty() && (u.back() == '/' || u.back() == ' ')) u.pop_back();
        Mod::get()->setSavedValue("gdps_url", u);
        Notification::create("Server URL Saved! Restart GD to apply.", NotificationIcon::Success)->show();
    }
    void onResetUrl(CCObject*) {
        Mod::get()->setSavedValue<std::string>("gdps_url", "");
        m_url->setString("");
        Notification::create("Reset to Official GD Servers!", NotificationIcon::Info)->show();
    }
    void onExport(CCObject*) {
        auto* ed = LevelEditorLayer::get();
        if (!ed || !ed->m_level) return;
        std::string raw = ZipUtils::decompressString(ed->getLevelString(), false, 0);
        if (raw.empty()) raw = ed->getLevelString();
        std::string name = ed->m_level->m_levelName.empty() ? "exported_level.txt" : (ed->m_level->m_levelName + ".txt");
        utils::file::FilePickOptions opts;
        opts.defaultPath = name;
        this->onClose(nullptr);
        async::spawn(utils::file::pick(utils::file::PickMode::SaveFile, opts), [raw](auto res) {
            if (res.isOk()) if (auto opt = res.unwrap()) {
                std::ofstream out(opt.value().native(), std::ios::binary);
                if (out.is_open()) { out << raw; Notification::create("Level Exported!", NotificationIcon::Success)->show(); }
            }
        });
    }
    void onImport(CCObject*) {
        utils::file::FilePickOptions opts;
        this->onClose(nullptr);
        async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [](auto res) {
            if (res.isOk()) if (auto opt = res.unwrap()) {
                std::ifstream in(opt.value().native(), std::ios::binary);
                if (!in.is_open()) return;
                std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                if (data.rfind("H4sI", 0) == 0) data = ZipUtils::decompressString(data, false, 0);
                if (auto* ed = LevelEditorLayer::get()) {
                    ed->createObjectsFromString(data, true, true);
                    ed->updateOptions();
                    Notification::create("Level Imported!", NotificationIcon::Success)->show();
                }
            }
        });
    }
public:
    static ToolsPopup* create() { auto r = new ToolsPopup(); if (r && r->init()) { r->autorelease(); return r; } CC_SAFE_DELETE(r); return nullptr; }
};
class GifPopup : public geode::Popup {
protected:
    TextInput *m_w = nullptr, *m_f = nullptr, *m_s = nullptr;
    CCMenuItemToggler *m_unl = nullptr, *m_fit = nullptr;

    bool init() {
        if (!Popup::init(415.0f, 245.0f)) return false;
        this->setTitle("GIF Importer & Mode Portal");
        auto sz = m_mainLayer->getContentSize();

        auto row = [&](const char* t, const char* d, float x, CommonFilter flt, TextInput*& o) {
            auto l = CCLabelBMFont::create(t, "bigFont.fnt");
            l->setScale(0.26f);
            l->setPosition({ sz.width / 2 + x - 32, sz.height - 58 });
            m_mainLayer->addChild(l);
            o = TextInput::create(54.0f, d);
            o->setString(d);
            o->setCommonFilter(flt);
            o->setPosition({ sz.width / 2 + x + 28, sz.height - 58 });
            m_mainLayer->addChild(o);
        };
        row("Width:", "96", -130, CommonFilter::Uint, m_w);
        row("Frames:", "20", -5, CommonFilter::Uint, m_f);
        row("Speed:", "1.0", 122, CommonFilter::Float, m_s);

        auto m = CCMenu::create();
        m->setPosition({ sz.width / 2, sz.height / 2 });
        m_mainLayer->addChild(m);

        auto tog = [&](const char* t, float x, bool on, CCMenuItemToggler*& o) {
            o = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.58f);
            o->toggle(on);
            o->setPosition({ x, 8 });
            m->addChild(o);
            auto l = CCLabelBMFont::create(t, "bigFont.fnt");
            l->setScale(0.25f);
            l->setAnchorPoint({ 0, 0.5f });
            l->setPosition({ sz.width / 2 + x + 16, sz.height / 2 + 8 });
            m_mainLayer->addChild(l);
        };
        tog("Auto-Fit", -135, true, m_fit);
        tog("Unlock Limits", 15, false, m_unl);

        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.62f), this, menu_selector(GifPopup::onPick));
        btn->setPosition({ -88, -42 }); m->addChild(btn);

        auto portalBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Mode Portal", "goldFont.fnt", "GJ_button_02.png", 0.62f), this, menu_selector(GifPopup::onPortal));
        portalBtn->setPosition({ 94, -42 }); m->addChild(portalBtn);

        auto trBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("GDPS / Share", "goldFont.fnt", "GJ_button_04.png", 0.55f), this, menu_selector(GifPopup::onTools));
        trBtn->setPosition({ 0, -90 }); m->addChild(trBtn);
        return true;
    }
    void onPortal(CCObject*) { this->onClose(nullptr); placeModePortal(LevelEditorLayer::get()); }
    void onTools(CCObject*) { this->onClose(nullptr); ToolsPopup::create()->show(); }
    void onPick(CCObject*) {
        GifCfg cfg;
        cfg.fit = m_fit && m_fit->isToggled();
        cfg.unl = m_unl && m_unl->isToggled();
        int w = std::atoi(m_w->getString().c_str());
        int f = std::atoi(m_f->getString().c_str());
        float s = std::atof(m_s->getString().c_str());
        cfg.w = cfg.unl ? (w >= 4 ? w : 150) : (w >= 8 && w <= 140 ? w : 96);
        cfg.f = cfg.unl ? (f >= 1 ? f : 100) : (f >= 1 && f <= 30 ? f : 20);
        cfg.spd = (s > 0.05f) ? s : 1.0f;

        utils::file::FilePickOptions opts;
        this->onClose(nullptr);
        async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [cfg](auto res) {
            if (res.isOk()) if (auto opt = res.unwrap()) if (auto* ed = LevelEditorLayer::get()) importGif(ed, opt.value(), cfg);
        });
    }
public:
    static GifPopup* create() { auto r = new GifPopup(); if (r && r->init()) { r->autorelease(); return r; } CC_SAFE_DELETE(r); return nullptr; }
};

struct ServerHook : Modify<ServerHook, CCHttpClient> {
    void send(CCHttpRequest* req) {
        std::string custom = Mod::get()->getSavedValue<std::string>("gdps_url", "");
        if (!custom.empty() && req) {
            std::string url = req->getUrl();
            std::string needle = std::string("boomlings.") + "com/database";
            size_t pos = url.find(needle);
            if (pos != std::string::npos) {
                std::string tail = url.substr(pos + needle.size());
                req->setUrl((custom + tail).c_str());
            }
        }
        CCHttpClient::send(req);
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
