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
#include <vector>

using namespace geode::prelude;

struct GifCfg {
    int width = 128, frames = 20;
    float delay = 0.08f;
    bool unlock = false, nativeRes = false, autoFit = true;
};

static ccHSVValue rgbToHsv(unsigned char r, unsigned char g, unsigned char b) {
    float rf = r / 255.0f, gf = g / 255.0f, bf = b / 255.0f;
    float cmax = std::max({ rf, gf, bf }), cmin = std::min({ rf, gf, bf }), diff = cmax - cmin, h = 0.0f;
    if (diff > 0.0001f) {
        if (cmax == rf) h = 60.0f * std::fmod(((gf - bf) / diff), 6.0f);
        else if (cmax == gf) h = 60.0f * (((bf - rf) / diff) + 2.0f);
        else h = 60.0f * (((rf - gf) / diff) + 4.0f);
    }
    if (h < 0.0f) h += 360.0f;
    float s = (cmax <= 0.0001f) ? 0.0f : (diff / cmax);
    return { (h > 180.0f) ? (h - 360.0f) : h, s, cmax, false, false };
}

static bool sameCol(const unsigned char* a, const unsigned char* b) {
    return std::abs((int)a[0] - b[0]) <= 12 && std::abs((int)a[1] - b[1]) <= 12 && std::abs((int)a[2] - b[2]) <= 12;
}

static void setSpawn(GameObject* o, int g, float d, int s) {
    auto* t = static_cast<SpawnTriggerGameObject*>(o);
    if (!t) return;
    t->m_targetGroupID = g; t->m_spawnDelay = d; t->m_isSpawnTriggered = true; t->m_isMultiTriggered = true;
    if (s > 0) t->addToGroup(s);
}

static void setTog(GameObject* o, int g, bool on, int s) {
    auto* t = static_cast<EffectGameObject*>(o);
    if (!t) return;
    t->m_targetGroupID = g; t->m_activateGroup = on; t->m_isSpawnTriggered = true; t->m_isMultiTriggered = true;
    if (s > 0) t->addToGroup(s);
}

static void importGif(LevelEditorLayer* ed, const asp::fs::Path& path, const GifCfg& cfg) {
    if (!ed) return;
    std::ifstream f(path.native(), std::ios::binary | std::ios::ate);
    if (!f.is_open()) { Notification::create("Cannot open file!", NotificationIcon::Error)->show(); return; }
    std::vector<unsigned char> buf(f.tellg()); f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(buf.data()), buf.size())) return;

    int* delays = nullptr; int w = 0, h = 0, n = 0, c = 0;
    unsigned char* data = stbi_load_gif_from_memory(buf.data(), (int)buf.size(), &delays, &w, &h, &n, &c, 4);
    if (!data) { data = stbi_load_from_memory(buf.data(), (int)buf.size(), &w, &h, &c, 4); n = 1; }
    if (!data || w <= 0 || h <= 0) { Notification::create("Invalid GIF/Image!", NotificationIcon::Error)->show(); return; }

    int outW = w, outH = h;
    if (cfg.autoFit && !cfg.nativeRes) { outW = cfg.unlock ? 180 : 128; outH = std::max(1, (int)std::round((float)h * ((float)outW / w))); }
    else if (!cfg.nativeRes) { outW = std::clamp(cfg.width, 8, cfg.unlock ? 512 : 160); outH = std::max(1, (int)std::round((float)h * ((float)outW / w))); }

    int totalF = cfg.unlock ? n : std::min(n, std::clamp(cfg.frames, 1, 35));
    float scale = std::clamp(22.0f / (float)outW, 0.06f, 0.5f), step = 29.2f * scale;
    size_t stride = (size_t)w * h * 4; int placed = 0;

    if (ed->m_levelSettings && ed->m_levelSettings->m_effectManager) {
        if (auto* ca = ed->m_levelSettings->m_effectManager->getColorAction(1)) {
            ca->m_fromColor = { 255, 255, 255 }; ca->m_toColor = { 255, 255, 255 }; ca->m_fromOpacity = 1.0f; ca->m_toOpacity = 1.0f;
        }
    }

    std::vector<unsigned char> row(outW * 4);
    for (int i = 0; i < totalF; ++i) {
        int fg = 100 + i; const unsigned char* ptr = data + (i * stride);
        for (int y = 0; y < outH; ++y) {
            int y0 = (y * h) / outH, y1 = std::max(y0 + 1, ((y + 1) * h) / outH);
            for (int x = 0; x < outW; ++x) {
                int x0 = (x * w) / outW, x1 = std::max(x0 + 1, ((x + 1) * w) / outW);
                int sr = 0, sg = 0, sb = 0, sa = 0, cnt = 0;
                for (int py = y0; py < y1; ++py) for (int px = x0; px < x1; ++px) {
                    size_t idx = ((size_t)py * w + px) * 4;
                    sr += ptr[idx]; sg += ptr[idx + 1]; sb += ptr[idx + 2]; sa += ptr[idx + 3]; ++cnt;
                }
                row[x * 4] = cnt ? sr / cnt : 0; row[x * 4 + 1] = cnt ? sg / cnt : 0; row[x * 4 + 2] = cnt ? sb / cnt : 0; row[x * 4 + 3] = cnt ? sa / cnt : 0;
            }
            for (int x = 0; x < outW; ) {
                if (row[x * 4 + 3] < 100) { ++x; continue; }
                int run = 1;
                while (x + run < outW && row[(x + run) * 4 + 3] >= 100 && sameCol(&row[x * 4], &row[(x + run) * 4])) ++run;
                if (auto* obj = ed->createObject(211, { 210.0f + (x + (run - 1) * 0.5f) * step, 135.0f + (outH - 1 - y) * step }, false)) {
                    obj->setScaleX(scale * run * 1.02f); obj->setScaleY(scale * 1.03f); obj->m_zLayer = ZLayer::B2;
                    if (!obj->m_baseColor) obj->m_baseColor = new GJSpriteColor();
                    obj->m_baseColor->m_colorID = 1; obj->m_baseColor->m_usesHSV = true;
                    obj->m_baseColor->m_hsv = rgbToHsv(row[x * 4], row[x * 4 + 1], row[x * 4 + 2]);
                    if (totalF > 1) obj->addToGroup(fg);
                    ++placed;
                }
                x += run;
            }
        }
        if (totalF > 1) {
            int sg = 300 + i, pf = 100 + (i == 0 ? totalF - 1 : i - 1), ns = 300 + ((i + 1) % totalF); float cx = 120.0f + i * 20.0f;
            if (i > 0) if (auto* ih = static_cast<EffectGameObject*>(ed->createObject(1049, { 30.0f, 300.0f + i * 12.0f }, false))) { ih->m_targetGroupID = fg; ih->m_activateGroup = false; }
            setTog(ed->createObject(1049, { cx, 360.0f }, false), fg, true, sg);
            setTog(ed->createObject(1049, { cx, 390.0f }, false), pf, false, sg);
            setSpawn(ed->createObject(1268, { cx, 420.0f }, false), ns, cfg.delay, sg);
        }
    }
    if (totalF > 1) if (auto* st = static_cast<SpawnTriggerGameObject*>(ed->createObject(1268, { 60.0f, 360.0f }, false))) { st->m_targetGroupID = 300; st->m_spawnDelay = 0.0f; }
    if (delays) stbi_image_free(delays);
    stbi_image_free(data);
    ed->updateOptions();
    Notification::create(fmt::format("Smooth {}x{} ({} frames, {} objs)!", outW, outH, totalF, placed), NotificationIcon::Success)->show();
}

class GifPopup : public geode::Popup {
protected:
    TextInput *m_w = nullptr, *m_f = nullptr, *m_fps = nullptr;
    CCMenuItemToggler *m_unl = nullptr, *m_nat = nullptr, *m_fit = nullptr;

    bool init() {
        if (!Popup::init(370.0f, 255.0f)) return false;
        this->setTitle("GIF & Image Importer (Smooth)");
        auto sz = m_mainLayer->getContentSize();
        auto row = [&](const char* t, const char* d, float y, TextInput*& o) {
            auto l = CCLabelBMFont::create(t, "bigFont.fnt"); l->setScale(0.32f); l->setPosition({ sz.width / 2 - 75, y }); m_mainLayer->addChild(l);
            o = TextInput::create(90.0f, d); o->setString(d); o->setCommonFilter(CommonFilter::Uint); o->setPosition({ sz.width / 2 + 75, y }); m_mainLayer->addChild(o);
        };
        row("Custom Width (px):", "128", sz.height - 50, m_w); row("Max Frames:", "20", sz.height - 82, m_f); row("FPS Speed:", "12", sz.height - 114, m_fps);
        auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        auto tog = [&](const char* t, float x, float lx, bool on, CCMenuItemToggler*& o) {
            o = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.6f); o->toggle(on); o->setPosition({ x, -24 }); m->addChild(o);
            auto l = CCLabelBMFont::create(t, "bigFont.fnt"); l->setScale(0.25f); l->setAnchorPoint({ 0, 0.5f }); l->setPosition({ sz.width / 2 + lx, sz.height / 2 - 24 }); m_mainLayer->addChild(l);
        };
        tog("Smooth Auto-Fit", -145, -128, true, m_fit); tog("Unlock Limits", -25, -8, false, m_unl); tog("Native Res", 85, 102, false, m_nat);
        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.75f), this, menu_selector(GifPopup::onPick));
        btn->setPosition({ 0, -82 }); m->addChild(btn);
        return true;
    }

    void onPick(CCObject*) {
        GifCfg cfg; cfg.autoFit = m_fit && m_fit->isToggled(); cfg.unlock = m_unl && m_unl->isToggled(); cfg.nativeRes = m_nat && m_nat->isToggled();
        int w = std::atoi(m_w->getString().c_str()), f = std::atoi(m_f->getString().c_str()), fps = std::atoi(m_fps->getString().c_str());
        cfg.width = cfg.unlock ? (w >= 4 ? w : 180) : (w >= 8 && w <= 160 ? w : 128);
        cfg.frames = cfg.unlock ? (f >= 1 ? f : 120) : (f >= 1 && f <= 35 ? f : 20);
        cfg.delay = 1.0f / (float)(fps >= 1 && fps <= 60 ? fps : 12);
        utils::file::FilePickOptions opts; opts.filters = { { "GIF & Images", { "*.gif", "*.png", "*.jpg", "*.jpeg" } } };
        this->onClose(nullptr);
        async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [cfg](auto res) {
            if (!res.isOk()) { Notification::create("Canceled.", NotificationIcon::Warning)->show(); return; }
            auto opt = res.unwrap(); if (!opt) { Notification::create("Canceled.", NotificationIcon::Warning)->show(); return; }
            if (auto* ed = LevelEditorLayer::get()) importGif(ed, opt.value(), cfg);
        });
    }
public:
    static GifPopup* create() { auto r = new GifPopup(); if (r && r->init()) { r->autorelease(); return r; } CC_SAFE_DELETE(r); return nullptr; }
};

class $modify(GifEditorUI, EditorUI) {
    bool init(LevelEditorLayer* ed) {
        if (!EditorUI::init(ed)) return false;
        auto sz = CCDirector::sharedDirector()->getWinSize();
        auto spr = CircleButtonSprite::createWithSpriteFrameName("GJ_plusBtn_001.png", 0.85f, CircleBaseColor::Green, CircleBaseSize::Small);
