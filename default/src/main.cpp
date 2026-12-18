#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/file.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <vector>

using namespace geode::prelude;

struct GifCfg {
    int width = 96, frames = 16;
    float delay = 0.08f;
    bool unlock = false, nativeRes = false, autoFit = true;
};

static int getColorChan(LevelEditorLayer* ed, unsigned char r, unsigned char g, unsigned char b, std::map<int, int>& pal, int& nextChan) {
    int qr = (r / 4) * 4, qg = (g / 4) * 4, qb = (b / 4) * 4;
    int key = (qr << 16) | (qg << 8) | qb;
    auto it = pal.find(key);
    if (it != pal.end()) return it->second;
    int chan = (nextChan <= 950) ? nextChan++ : 10;
    pal[key] = chan;
    if (ed->m_levelSettings && ed->m_levelSettings->m_effectManager) {
        if (auto* ca = ed->m_levelSettings->m_effectManager->getColorAction(chan)) {
            ca->m_fromColor = { (unsigned char)qr, (unsigned char)qg, (unsigned char)qb };
            ca->m_toColor = { (unsigned char)qr, (unsigned char)qg, (unsigned char)qb };
            ca->m_fromOpacity = 1.0f; ca->m_toOpacity = 1.0f;
        }
    }
    return chan;
}

static void setupSpawn(GameObject* obj, int grp, float delay, int self) {
    auto* t = static_cast<SpawnTriggerGameObject*>(obj);
    if (!t) return;
    t->m_targetGroupID = grp; t->m_spawnDelay = delay;
    t->m_isSpawnTriggered = true; t->m_isMultiTriggered = true;
    if (self > 0) t->addToGroup(self);
}

static void setupToggle(GameObject* obj, int grp, bool on, int self) {
    auto* t = static_cast<EffectGameObject*>(obj);
    if (!t) return;
    t->m_targetGroupID = grp; t->m_activateGroup = on;
    t->m_isSpawnTriggered = true; t->m_isMultiTriggered = true;
    if (self > 0) t->addToGroup(self);
}

static void importGif(LevelEditorLayer* ed, const asp::fs::Path& path, const GifCfg& cfg) {
    if (!ed) return;
    std::ifstream f(path.native(), std::ios::binary | std::ios::ate);
    if (!f.is_open()) { Notification::create("Cannot open file!", NotificationIcon::Error)->show(); return; }
    std::vector<unsigned char> buf(f.tellg());
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(buf.data()), buf.size())) return;

    int* delays = nullptr;
    int w = 0, h = 0, n = 0, c = 0;
    unsigned char* data = stbi_load_gif_from_memory(buf.data(), (int)buf.size(), &delays, &w, &h, &n, &c, 4);
    if (!data) { data = stbi_load_from_memory(buf.data(), (int)buf.size(), &w, &h, &c, 4); n = 1; }
    if (!data || w <= 0 || h <= 0) { Notification::create("Invalid GIF/Image!", NotificationIcon::Error)->show(); return; }

    int outW = w, outH = h;
    if (cfg.autoFit && !cfg.nativeRes) {
        outW = cfg.unlock ? 140 : 96;
        outH = std::max(1, (int)std::round((float)h * ((float)outW / w)));
    } else if (!cfg.nativeRes) {
        outW = std::clamp(cfg.width, 8, cfg.unlock ? 512 : 120);
        outH = std::max(1, (int)std::round((float)h * ((float)outW / w)));
    }

    int totalF = cfg.unlock ? n : std::min(n, std::clamp(cfg.frames, 1, 30));
    // Auto-scale pixel block size so high-res images fit cleanly inside one screen (~21 grid blocks wide)
    float scale = std::clamp(21.0f / (float)outW, 0.08f, 0.5f);
    float step = 28.5f * scale;
    size_t stride = (size_t)w * h * 4;
    int nextChan = 10;
    std::map<int, int> pal;

    for (int i = 0; i < totalF; ++i) {
        int frameGrp = 100 + i;
        const unsigned char* ptr = data + (i * stride);
        for (int y = 0; y < outH; ++y) {
            int y0 = (y * h) / outH, y1 = std::max(y0 + 1, ((y + 1) * h) / outH);
            for (int x = 0; x < outW; ++x) {
                int x0 = (x * w) / outW, x1 = std::max(x0 + 1, ((x + 1) * w) / outW);
                // Area-average pixels inside block for crisp anti-aliased detail
                int sr = 0, sg = 0, sb = 0, sa = 0, cnt = 0;
                for (int py = y0; py < y1; ++py) {
                    for (int px = x0; px < x1; ++px) {
                        size_t idx = ((size_t)py * w + px) * 4;
                        sr += ptr[idx]; sg += ptr[idx + 1]; sb += ptr[idx + 2]; sa += ptr[idx + 3];
                        ++cnt;
                    }
                }
                if (cnt == 0 || (sa / cnt) < 100) continue;
                int chan = getColorChan(ed, (unsigned char)(sr / cnt), (unsigned char)(sg / cnt), (unsigned char)(sb / cnt), pal, nextChan);
                if (auto* obj = ed->createObject(211, { 210.0f + x * step, 135.0f + (outH - 1 - y) * step }, false)) {
                    obj->setScale(scale); obj->m_zLayer = ZLayer::B2;
                    if (obj->m_baseColor) obj->m_baseColor->m_colorID = chan;
                    if (totalF > 1) obj->addToGroup(frameGrp);
                }
            }
        }
        if (totalF > 1) {
            int stepGrp = 300 + i, prevFrame = 100 + ((i == 0) ? (totalF - 1) : (i - 1)), nextStep = 300 + ((i + 1) % totalF);
            float colX = 120.0f + (i * 20.0f);
            if (i > 0) {
                if (auto* initH = static_cast<EffectGameObject*>(ed->createObject(1049, { 30.0f, 300.0f + i * 12.0f }, false))) {
                    initH->m_targetGroupID = frameGrp; initH->m_activateGroup = false;
                }
            }
            setupToggle(ed->createObject(1049, { colX, 360.0f }, false), frameGrp, true, stepGrp);
            setupToggle(ed->createObject(1049, { colX, 390.0f }, false), prevFrame, false, stepGrp);
            setupSpawn(ed->createObject(1268, { colX, 420.0f }, false), nextStep, cfg.delay, stepGrp);
        }
    }
    if (totalF > 1) {
        if (auto* st = static_cast<SpawnTriggerGameObject*>(ed->createObject(1268, { 60.0f, 360.0f }, false))) {
            st->m_targetGroupID = 300; st->m_spawnDelay = 0.0f;
        }
    }
    if (delays) stbi_image_free(delays);
    stbi_image_free(data);
    ed->updateOptions();
    Notification::create(fmt::format("Built HD {}x{} ({} frames)!", outW, outH, totalF), NotificationIcon::Success)->show();
}

class GifPopup : public geode::Popup {
protected:
    TextInput *m_w = nullptr, *m_f = nullptr, *m_fps = nullptr;
    CCMenuItemToggler *m_unl = nullptr, *m_nat = nullptr, *m_fit = nullptr;

    bool init() {
        if (!Popup::init(370.0f, 255.0f)) return false;
        this->setTitle("GIF & Image Importer (HD)");
        auto sz = m_mainLayer->getContentSize();
        auto addRow = [&](const char* txt, const char* def, float y, TextInput*& out) {
            auto lbl = CCLabelBMFont::create(txt, "bigFont.fnt");
            lbl->setScale(0.32f); lbl->setPosition({ sz.width / 2 - 75, y }); m_mainLayer->addChild(lbl);
            out = TextInput::create(90.0f, def); out->setString(def); out->setCommonFilter(CommonFilter::Uint);
            out->setPosition({ sz.width / 2 + 75, y }); m_mainLayer->addChild(out);
        };
        addRow("Custom Width (px):", "96", sz.height - 50, m_w);
        addRow("Max Frames:", "16", sz.height - 82, m_f);
        addRow("FPS Speed:", "12", sz.height - 114, m_fps);

        auto menu = CCMenu::create(); menu->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(menu);
        auto addTog = [&](const char* txt, float x, float lx, bool on, CCMenuItemToggler*& out) {
            out = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.6f);
            out->toggle(on); out->setPosition({ x, -24 }); menu->addChild(out);
            auto l = CCLabelBMFont::create(txt, "bigFont.fnt");
            l->setScale(0.25f); l->setAnchorPoint({ 0, 0.5f }); l->setPosition({ sz.width / 2 + lx, sz.height / 2 - 24 }); m_mainLayer->addChild(l);
        };
        addTog("HD Auto-Fit", -145, -128, true, m_fit);
        addTog("Unlock Limits", -25, -8, false, m_unl);
        addTog("Native Res", 85, 102, false, m_nat);

        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.75f), this, menu_selector(GifPopup::onPick));
        btn->setPosition({ 0, -82 }); menu->addChild(btn);
        return true;
    }

    void onPick(CCObject*) {
        GifCfg cfg;
        cfg.autoFit = m_fit && m_fit->isToggled();
        cfg.unlock = m_unl && m_unl->isToggled();
        cfg.nativeRes = m_nat && m_nat->isToggled();
        int w = std::atoi(m_w->getString().c_str()), f = std::atoi(m_f->getString().c_str()), fps = std::atoi(m_fps->getString().c_str());
        cfg.width = cfg.unlock ? (w >= 4 ? w : 140) : (w >= 8 && w <= 120 ? w : 96);
        cfg.frames = cfg.unlock ? (f >= 1 ? f : 120) : (f >= 1 && f <= 30 ? f : 16);
        cfg.delay = 1.0f / (float)(fps >= 1 && fps <= 60 ? fps : 12);

        utils::file::FilePickOptions opts;
        opts.filters = { { "GIF & Images", { "*.gif", "*.png", "*.jpg", "*.jpeg" } } };
        this->onClose(nullptr);

        async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [cfg](auto res) {
            if (!res.isOk()) { Notification::create("Canceled.", NotificationIcon::Warning)->show(); return; }
            auto opt = res.unwrap();
            if (!opt) { Notification::create("Canceled.", NotificationIcon::Warning)->show(); return; }
            if (auto* ed = LevelEditorLayer::get()) importGif(ed, opt.value(), cfg);
        });
    }
public:
    static GifPopup* create() {
        auto r = new GifPopup();
        if (r && r->init()) { r->autorelease(); return r; }
        CC_SAFE_DELETE(r); return nullptr;
    }
};

class $modify(GifEditorUI, EditorUI) {
    bool init(LevelEditorLayer* ed) {
        if (!EditorUI::init(ed)) return false;
        auto sz = CCDirector::sharedDirector()->getWinSize();
        auto spr = CircleButtonSprite::createWithSpriteFrameName("GJ_plusBtn_001.png", 0.85f, CircleBaseColor::Green, CircleBaseSize::Small);
