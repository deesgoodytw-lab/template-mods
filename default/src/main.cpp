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
#include <string>
#include <vector>

using namespace geode::prelude;

struct GifCfg { int width = 96, frames = 20; float delay = 0.08f; bool unlock = false, autoFit = true, camFocus = true; };

static bool sameCol(const unsigned char* a, const unsigned char* b) { return std::abs((int)a[0] - b[0]) <= 16 && std::abs((int)a[1] - b[1]) <= 16 && std::abs((int)a[2] - b[2]) <= 16; }

static int getRGBChan(unsigned char r, unsigned char g, unsigned char b, std::map<int, int>& pal, int& nextChan, std::string& trigStr) {
    int qr = (r / 8) * 8, qg = (g / 8) * 8, qb = (b / 8) * 8, key = (qr << 16) | (qg << 8) | qb;
    auto it = pal.find(key); if (it != pal.end()) return it->second;
    int chan = (nextChan <= 950) ? nextChan++ : 10; pal[key] = chan;
    trigStr += fmt::format("1,899,2,0,3,{},7,{},8,{},9,{},10,0,23,{};", 300 + (chan % 300), qr, qg, qb, chan);
    return chan;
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

    int outW = cfg.autoFit ? (cfg.unlock ? 150 : 96) : std::clamp(cfg.width, 8, cfg.unlock ? 400 : 140);
    int outH = std::max(1, (int)std::round((float)h * ((float)outW / w)));
    int totalF = cfg.unlock ? n : std::min(n, std::clamp(cfg.frames, 1, 30));
    float baseScale = std::clamp(22.0f / (float)outW, 0.06f, 0.5f), step = 29.5f * baseScale, s917 = baseScale * 4.0f;
    size_t stride = (size_t)w * h * 4; int nextChan = 10;
    std::map<int, int> pal; std::string lvl; std::vector<unsigned char> row(outW * 4);

    for (int i = 0; i < totalF; ++i) {
        int fg = 100 + i; const unsigned char* ptr = data + (i * stride);
        for (int y = 0; y < outH; ++y) {
            int y0 = (y * h) / outH, y1 = std::max(y0 + 1, ((y + 1) * h) / outH);
            for (int x = 0; x < outW; ++x) {
                int x0 = (x * w) / outW, x1 = std::max(x0 + 1, ((x + 1) * w) / outW);
                int sr = 0, sg = 0, sb = 0, sa = 0, cnt = 0;
                for (int py = y0; py < y1; ++py) for (int px = x0; px < x1; ++px) { size_t idx = ((size_t)py * w + px) * 4; sr += ptr[idx]; sg += ptr[idx + 1]; sb += ptr[idx + 2]; sa += ptr[idx + 3]; ++cnt; }
                row[x * 4] = cnt ? sr / cnt : 0; row[x * 4 + 1] = cnt ? sg / cnt : 0; row[x * 4 + 2] = cnt ? sb / cnt : 0; row[x * 4 + 3] = cnt ? sa / cnt : 0;
            }
            for (int x = 0; x < outW; ) {
                if (row[x * 4 + 3] < 100) { ++x; continue; }
                int run = 1; while (x + run < outW && row[(x + run) * 4 + 3] >= 100 && sameCol(&row[x * 4], &row[(x + run) * 4])) ++run;
                int chan = getRGBChan(row[x * 4], row[x * 4 + 1], row[x * 4 + 2], pal, nextChan, lvl);
                float px = 210.0f + (x + (run - 1) * 0.5f) * step, py = 135.0f + (outH - 1 - y) * step;
                std::string grp = (totalF > 1) ? fmt::format(",57,{}", fg) : "";
                lvl += fmt::format("1,917,2,{:.2f},3,{:.2f},21,{},22,{},128,{:.3f},129,{:.3f}{};", px, py, chan, chan, s917 * run * 1.03f, s917 * 1.04f, grp);
                x += run;
            }
        }
        if (totalF > 1) {
            int sg = 300 + i, pf = 100 + (i == 0 ? totalF - 1 : i - 1), ns = 300 + ((i + 1) % totalF); float cx = 120.0f + i * 20.0f;
            if (i > 0) lvl += fmt::format("1,1049,2,30,3,{},51,{},56,0;", 300 + i * 12, fg);
            lvl += fmt::format("1,1049,2,{:.1f},3,360,51,{},56,1,57,{},62,1,87,1;", cx, fg, sg);
            lvl += fmt::format("1,1049,2,{:.1f},3,390,51,{},56,0,57,{},62,1,87,1;", cx, pf, sg);
            lvl += fmt::format("1,1268,2,{:.1f},3,420,51,{},63,{:.3f},57,{},62,1,87,1;", cx, ns, cfg.delay, sg);
        }
    }
    if (totalF > 1) lvl += "1,1268,2,60,3,360,51,300,63,0;";

    // Camera Focus & Jump-to-Exit (Group 499 = Target Anchor, Group 500 = Exit/Restore)
    if (cfg.camFocus) {
        float midX = 210.0f + (outW * 0.5f) * step, midY = 135.0f + (outH * 0.5f) * step;
        lvl += fmt::format("1,1765,2,{:.1f},3,{:.1f},57,499;", midX, midY); // Invisible center anchor (Group 499)
        lvl += "1,1913,2,60,3,300,10,0.4,371,1.65,85,1;"; // Zoom in 1.65x smoothly at X=60
        lvl += "1,1914,2,60,3,330,10,0.4,51,499,85,1;"; // Static camera lock onto Group 499
        lvl += "1,1595,2,60,3,270,51,500,82,1;"; // Touch trigger (Jump to activate Exit Group 500)
        lvl += "1,1913,2,90,3,300,10,0.4,371,1.0,85,1,57,500,62,1;"; // Zoom back out to 1.0x on jump
        lvl += "1,1914,2,90,3,330,10,0.4,111,1,57,500,62,1;"; // Exit static camera lock on jump
    }
    if (delays) stbi_image_free(delays); stbi_image_free(data);
    ed->createObjectsFromString(lvl, true, true); ed->updateOptions();
    Notification::create(fmt::format("Built {}x{} ({} frames)!", outW, outH, totalF), NotificationIcon::Success)->show();
}

class GifPopup : public geode::Popup {
protected:
    TextInput *m_w = nullptr, *m_f = nullptr; CCMenuItemToggler *m_unl = nullptr, *m_fit = nullptr, *m_cam = nullptr;
    bool init() {
        if (!Popup::init(370.0f, 240.0f)) return false;
        this->setTitle("GIF & Image Importer"); auto sz = m_mainLayer->getContentSize();
        auto row = [&](const char* t, const char* d, float x, TextInput*& o) { auto l = CCLabelBMFont::create(t, "bigFont.fnt"); l->setScale(0.3f); l->setPosition({ sz.width / 2 + x - 35, sz.height - 58 }); m_mainLayer->addChild(l); o = TextInput::create(70.0f, d); o->setString(d); o->setCommonFilter(CommonFilter::Uint); o->setPosition({ sz.width / 2 + x + 38, sz.height - 58 }); m_mainLayer->addChild(o); };
        row("Width:", "96", -85, m_w); row("Frames:", "20", 75, m_f);
        auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        auto tog = [&](const char* t, float x, float y, bool on, CCMenuItemToggler*& o) { o = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.58f); o->toggle(on); o->setPosition({ x, y }); m->addChild(o); auto l = CCLabelBMFont::create(t, "bigFont.fnt"); l->setScale(0.25f); l->setAnchorPoint({ 0, 0.5f }); l->setPosition({ sz.width / 2 + x + 16, sz.height / 2 + y }); m_mainLayer->addChild(l); };
        tog("Auto-Fit", -135, 10, true, m_fit); tog("Unlock Limits", 15, 10, false, m_unl);
        tog("Cam Zoom (Jump to Exit)", -135, -24, true, m_cam);
        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.75f), this, menu_selector(GifPopup::onPick));
        btn->setPosition({ 0, -72 }); m->addChild(btn); return true;
    }
    void onPick(CCObject*) {
        GifCfg cfg; cfg.autoFit = m_fit && m_fit->isToggled(); cfg.unlock = m_unl && m_unl->isToggled(); cfg.camFocus = m_cam && m_cam->isToggled();
        int w = std::atoi(m_w->getString().c_str()), f = std::atoi(m_f->getString().c_str());
        cfg.width = cfg.unlock ? (w >= 4 ? w : 150) : (w >= 8 && w <= 140 ? w : 96); cfg.frames = cfg.unlock ? (f >= 1 ? f : 100) : (f >= 1 && f <= 30 ? f : 20);
        utils::file::FilePickOptions opts; opts.filters = { { "GIF & Images", { "*.gif", "*.png", "*.jpg", "*.jpeg" } } }; this->onClose(nullptr);
        async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [cfg](auto res) {
            if (!res.isOk()) return; auto opt = res.unwrap(); if (!opt) return;
            std::ifstream f(opt.value().native(), std::ios::binary | std::ios::ate); std::vector<unsigned char> buf(f.tellg()); f.seekg(0, std::ios::beg);
            if (f.read(reinterpret_cast<char*>(buf.data()), buf.size())) if (auto* ed = LevelEditorLayer::get()) importGif(ed, opt.value(), cfg);
        });
    }
public:
    static GifPopup* create() { auto r = new GifPopup(); if (r && r->init()) { r->autorelease(); return r; } CC_SAFE_DELETE(r); return nullptr; }
};

class $modify(GifEditorUI, EditorUI) {
    bool init(LevelEditorLayer* ed) { if (!EditorUI::init(ed)) return false; auto btn = CCMenuItemSpriteExtra::create(CircleButtonSprite::createWithSpriteFrameName("GJ_plusBtn_001.png", 0.85f, CircleBaseColor::Green, CircleBaseSize::Small), this, menu_selector(GifEditorUI::onBtn)); auto m = CCMenu::create(); m->setPosition({ 185.0f, CCDirector::sharedDirector()->getWinSize().height - 25.0f }); m->addChild(btn); this->addChild(m, 10); return true; }
    void onBtn(CCObject*) { GifPopup::create()->show(); }
};
