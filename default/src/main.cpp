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
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace geode::prelude;

struct GifCfg { int w = 96, f = 20; float d = 0.08f; bool unl = false, fit = true; };
static bool s_brushOn = false;
static int s_biome = 0, s_brushRad = 2;
static std::set<std::pair<int, int>> s_painted;

static bool sameCol(const unsigned char* a, const unsigned char* b) { return std::abs((int)a[0] - b[0]) <= 16 && std::abs((int)a[1] - b[1]) <= 16 && std::abs((int)a[2] - b[2]) <= 16; }

static int getChan(unsigned char r, unsigned char g, unsigned char b, std::map<int, int>& pal, int& nc, std::string& ts) {
    int qr = (r / 8) * 8, qg = (g / 8) * 8, qb = (b / 8) * 8, k = (qr << 16) | (qg << 8) | qb;
    auto it = pal.find(k); if (it != pal.end()) return it->second;
    int ch = (nc <= 950) ? nc++ : 10; pal[k] = ch;
    ts += fmt::format("1,899,2,0,3,{},7,{},8,{},9,{},10,0,23,{};", 300 + (ch % 300), qr, qg, qb, ch);
    return ch;
}

static void setupBiomePalette(LevelEditorLayer* ed, int b) {
    std::string s;
    if (b == 0) s = "1,899,2,0,3,270,7,28,8,34,9,48,10,0,23,401;1,899,2,0,3,285,7,55,8,68,9,92,10,0,23,402;1,899,2,0,3,300,7,0,8,240,9,255,10,0,23,403;1,1006,2,0,3,315,51,403,7,180,8,255,9,255,10,0.4,11,0.2,12,0.5;";
    else if (b == 1) s = "1,899,2,0,3,270,7,14,8,12,9,32,10,0,23,401;1,899,2,0,3,285,7,255,8,25,9,145,10,0,23,402;1,899,2,0,3,300,7,0,8,255,9,215,10,0,23,403;1,1006,2,0,3,315,51,402,7,255,8,150,9,220,10,0.3,11,0.15,12,0.4;";
    else s = "1,899,2,0,3,270,7,62,8,58,9,48,10,0,23,401;1,899,2,0,3,285,7,48,8,145,9,62,10,0,23,402;1,899,2,0,3,300,7,255,8,215,9,85,10,0,23,403;1,1006,2,0,3,315,51,403,7,255,8,245,9,170,10,0.6,11,0.3,12,0.7;";
    ed->createObjectsFromString(s, true, true);
}

static void paintBiomeAt(LevelEditorLayer* ed, CCPoint worldPos) {
    if (!ed) return;
    if (s_painted.empty()) setupBiomePalette(ed, s_biome);
    int cx = (int)std::floor(worldPos.x / 30.0f), cy = (int)std::floor(worldPos.y / 30.0f);
    std::string lvl;
    for (int dy = -s_brushRad; dy <= s_brushRad; ++dy) {
        for (int dx = -s_brushRad; dx <= s_brushRad; ++dx) {
            if (dx * dx + dy * dy > s_brushRad * s_brushRad) continue;
            int gx = cx + dx, gy = cy + dy;
            if (gy < 4 || !s_painted.insert({ gx, gy }).second) continue;
            float px = gx * 30.0f + 15.0f, py = gy * 30.0f + 15.0f;
            int rot = (std::rand() % 4) * 90;
            lvl += fmt::format("1,1,2,{:.1f},3,{:.1f},6,{},21,401,22,402;", px, py, rot);
            if ((gx + gy) % 2 == 0) lvl += fmt::format("1,917,2,{:.1f},3,{:.1f},6,{},21,402,22,402,128,1.15,129,1.15;", px + (std::rand() % 7 - 3), py + (std::rand() % 7 - 3), std::rand() % 360);
            if (dy == s_brushRad || (dx * dx + (dy + 1) * (dy + 1) > s_brushRad * s_brushRad)) {
                lvl += fmt::format("1,1888,2,{:.1f},3,{:.1f},6,{},21,403,128,1.3,129,0.7;", px, py + 15.0f, (std::rand() % 21) - 10);
                if (std::rand() % 3 == 0) lvl += fmt::format("1,8,2,{:.1f},3,{:.1f},21,403,22,403,128,0.85,129,0.95;", px, py + 24.0f);
            }
            if (dy == -s_brushRad || (dx * dx + (dy - 1) * (dy - 1) > s_brushRad * s_brushRad)) {
                int len = 1 + (std::rand() % 3);
                for (int v = 1; v <= len; ++v) lvl += fmt::format("1,1753,2,{:.1f},3,{:.1f},6,180,21,402,128,0.75,129,1.0;", px, py - v * 22.0f);
                if (std::rand() % 2 == 0) lvl += fmt::format("1,1888,2,{:.1f},3,{:.1f},6,180,21,403,128,1.1,129,0.8;", px, py - 18.0f);
            }
        }
    }
    if (!lvl.empty()) { ed->createObjectsFromString(lvl, true, true); ed->updateOptions(); }
}
static void importGif(LevelEditorLayer* ed, const asp::fs::Path& path, const GifCfg& cfg) {
    if (!ed) return;
    std::ifstream f(path.native(), std::ios::binary | std::ios::ate); if (!f.is_open()) return;
    std::vector<unsigned char> buf(f.tellg()); f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(buf.data()), buf.size())) return;
    int* dly = nullptr; int w = 0, h = 0, n = 0, c = 0;
    unsigned char* data = stbi_load_gif_from_memory(buf.data(), (int)buf.size(), &dly, &w, &h, &n, &c, 4);
    if (!data) { data = stbi_load_from_memory(buf.data(), (int)buf.size(), &w, &h, &c, 4); n = 1; }
    if (!data || w <= 0 || h <= 0) return;
    int outW = cfg.fit ? (cfg.unl ? 150 : 96) : std::clamp(cfg.w, 8, cfg.unl ? 400 : 140), outH = std::max(1, (int)std::round((float)h * ((float)outW / w)));
    int totF = cfg.unl ? n : std::min(n, std::clamp(cfg.f, 1, 30));
    float bs = std::clamp(22.0f / (float)outW, 0.06f, 0.5f), st = 29.5f * bs, s9 = bs * 4.0f;
    size_t stride = (size_t)w * h * 4; int nc = 10; std::map<int, int> pal; std::string lvl; std::vector<unsigned char> row(outW * 4);
    for (int i = 0; i < totF; ++i) {
        int fg = 100 + i; const unsigned char* ptr = data + (i * stride);
        for (int y = 0; y < outH; ++y) {
            int y0 = (y * h) / outH, y1 = std::max(y0 + 1, ((y + 1) * h) / outH);
            for (int x = 0; x < outW; ++x) {
                int x0 = (x * w) / outW, x1 = std::max(x0 + 1, ((x + 1) * w) / outW), sr = 0, sg = 0, sb = 0, sa = 0, cnt = 0;
                for (int py = y0; py < y1; ++py) for (int px = x0; px < x1; ++px) { size_t idx = ((size_t)py * w + px) * 4; sr += ptr[idx]; sg += ptr[idx + 1]; sb += ptr[idx + 2]; sa += ptr[idx + 3]; ++cnt; }
                row[x * 4] = cnt ? sr / cnt : 0; row[x * 4 + 1] = cnt ? sg / cnt : 0; row[x * 4 + 2] = cnt ? sb / cnt : 0; row[x * 4 + 3] = cnt ? sa / cnt : 0;
            }
            for (int x = 0; x < outW; ) {
                if (row[x * 4 + 3] < 100) { ++x; continue; }
                int run = 1; while (x + run < outW && row[(x + run) * 4 + 3] >= 100 && sameCol(&row[x * 4], &row[(x + run) * 4])) ++run;
                int ch = getChan(row[x * 4], row[x * 4 + 1], row[x * 4 + 2], pal, nc, lvl);
                lvl += fmt::format("1,917,2,{:.2f},3,{:.2f},21,{},22,{},128,{:.3f},129,{:.3f}{};", 210.0f + (x + (run - 1) * 0.5f) * st, 135.0f + (outH - 1 - y) * st, ch, ch, s9 * run * 1.03f, s9 * 1.04f, (totF > 1) ? fmt::format(",57,{}", fg) : "");
                x += run;
            }
        }
        if (totF > 1) {
            int sg = 300 + i, pf = 100 + (i == 0 ? totF - 1 : i - 1), ns = 300 + ((i + 1) % totF); float cx = 120.0f + i * 20.0f;
            if (i > 0) lvl += fmt::format("1,1049,2,30,3,{},51,{},56,0;", 300 + i * 12, fg);
            lvl += fmt::format("1,1049,2,{:.1f},3,360,51,{},56,1,57,{},62,1,87,1;1,1049,2,{:.1f},3,390,51,{},56,0,57,{},62,1,87,1;1,1268,2,{:.1f},3,420,51,{},63,{:.3f},57,{},62,1,87,1;", cx, fg, sg, cx, pf, sg, cx, ns, cfg.d, sg);
        }
    }
    if (totF > 1) lvl += "1,1268,2,60,3,360,51,300,63,0;";
    if (dly) stbi_image_free(dly); stbi_image_free(data);
    ed->createObjectsFromString(lvl, true, true); ed->updateOptions();
    Notification::create(fmt::format("Built {}x{} ({} frames)!", outW, outH, totF), NotificationIcon::Success)->show();
}
class BiomePopup : public geode::Popup {
protected:
    void updateLabel(CCLabelBMFont* l) {
        const char* bNames[3] = { "Biome: Caverns", "Biome: Cyberpunk", "Biome: Overgrown Ruins" };
        l->setString(fmt::format("{}  |  Size: {}", bNames[s_biome], s_brushRad).c_str());
    }
    bool init() {
        if (!Popup::init(360.0f, 225.0f)) return false;
        this->setTitle("Brush & Biome Terrain"); auto sz = m_mainLayer->getContentSize();
        auto lbl = CCLabelBMFont::create("", "goldFont.fnt"); lbl->setScale(0.45f); lbl->setPosition({ sz.width / 2, sz.height - 55 }); lbl->setTag(99); m_mainLayer->addChild(lbl); updateLabel(lbl);
        auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        auto addBtn = [&](const char* t, const char* bg, float x, float y, SEL_MenuHandler cb) {
            auto b = CCMenuItemSpriteExtra::create(ButtonSprite::create(t, "bigFont.fnt", bg, 0.55f), this, cb);
            b->setPosition({ x, y }); m->addChild(b);
        };
        addBtn("Switch Biome", "GJ_button_04.png", -80, 12, menu_selector(BiomePopup::onBiome));
        addBtn("Brush Size +", "GJ_button_04.png", 80, 12, menu_selector(BiomePopup::onSize));
        addBtn(s_brushOn ? "Brush: ON (Paint)" : "Brush: OFF", s_brushOn ? "GJ_button_01.png" : "GJ_button_06.png", -75, -52, menu_selector(BiomePopup::onToggle));
        addBtn("New Stroke", "GJ_button_05.png", 85, -52, menu_selector(BiomePopup::onReset));
        return true;
    }
    void onBiome(CCObject*) { s_biome = (s_biome + 1) % 3; s_painted.clear(); if (auto* l = static_cast<CCLabelBMFont*>(m_mainLayer->getChildByTag(99))) updateLabel(l); }
    void onSize(CCObject*) { s_brushRad = (s_brushRad % 4) + 1; if (auto* l = static_cast<CCLabelBMFont*>(m_mainLayer->getChildByTag(99))) updateLabel(l); }
    void onReset(CCObject*) { s_painted.clear(); Notification::create("Brush stroke cleared!", NotificationIcon::Info)->show(); }
    void onToggle(CCObject*) { s_brushOn = !s_brushOn; this->onClose(nullptr); Notification::create(s_brushOn ? "Brush ON: Drag finger/mouse on grid!" : "Brush OFF", NotificationIcon::Success)->show(); }
public:
    static BiomePopup* create() { auto r = new BiomePopup(); if (r && r->init()) { r->autorelease(); return r; } CC_SAFE_DELETE(r); return nullptr; }
};

class GifPopup : public geode::Popup {
protected:
    TextInput *m_w = nullptr, *m_f = nullptr; CCMenuItemToggler *m_unl = nullptr, *m_fit = nullptr;
    bool init() {
        if (!Popup::init(370.0f, 225.0f)) return false;
        this->setTitle("GIF Importer & Biome Brush"); auto sz = m_mainLayer->getContentSize();
        auto row = [&](const char* t, const char* d, float x, TextInput*& o) { auto l = CCLabelBMFont::create(t, "bigFont.fnt"); l->setScale(0.3f); l->setPosition({ sz.width / 2 + x - 35, sz.height - 58 }); m_mainLayer->addChild(l); o = TextInput::create(70.0f, d); o->setString(d); o->setCommonFilter(CommonFilter::Uint); o->setPosition({ sz.width / 2 + x + 38, sz.height - 58 }); m_mainLayer->addChild(o); };
        row("Width:", "96", -85, m_w); row("Frames:", "20", 75, m_f);
        auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        auto tog = [&](const char* t, float x, bool on, CCMenuItemToggler*& o) { o = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.58f); o->toggle(on); o->setPosition({ x, 2 }); m->addChild(o); auto l = CCLabelBMFont::create(t, "bigFont.fnt"); l->setScale(0.25f); l->setAnchorPoint({ 0, 0.5f }); l->setPosition({ sz.width / 2 + x + 16, sz.height / 2 + 2 }); m_mainLayer->addChild(l); };
        tog("Auto-Fit", -135, true, m_fit); tog("Unlock Limits", 15, false, m_unl);
        auto brBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Brush & Biome", "goldFont.fnt", "GJ_button_04.png", 0.68f), this, menu_selector(GifPopup::onBrush)); brBtn->setPosition({ -78, -58 }); m->addChild(brBtn);
        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.68f), this, menu_selector(GifPopup::onPick)); btn->setPosition({ 78, -58 }); m->addChild(btn); return true;
    }
    void onBrush(CCObject*) { this->onClose(nullptr); BiomePopup::create()->show(); }
    void onPick(CCObject*) { GifCfg cfg; cfg.fit = m_fit && m_fit->isToggled(); cfg.unl = m_unl && m_unl->isToggled(); int w = std::atoi(m_w->getString().c_str()), f = std::atoi(m_f->getString().c_str()); cfg.w = cfg.unl ? (w >= 4 ? w : 150) : (w >= 8 && w <= 140 ? w : 96); cfg.f = cfg.unl ? (f >= 1 ? f : 100) : (f >= 1 && f <= 30 ? f : 20); utils::file::FilePickOptions opts; this->onClose(nullptr); async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [cfg](auto res) { if (res.isOk()) if (auto opt = res.unwrap()) if (auto* ed = LevelEditorLayer::get()) importGif(ed, opt.value(), cfg); }); }
public:
    static GifPopup* create() { auto r = new GifPopup(); if (r && r->init()) { r->autorelease(); return r; } CC_SAFE_DELETE(r); return nullptr; }
};

struct GifEditorUI : Modify<GifEditorUI, EditorUI> {
    bool init(LevelEditorLayer* ed) { if (!EditorUI::init(ed)) return false; auto btn = CCMenuItemSpriteExtra::create(CircleButtonSprite::createWithSpriteFrameName("GJ_plusBtn_001.png", 0.85f, CircleBaseColor::Green, CircleBaseSize::Small), this, menu_selector(GifEditorUI::onBtn)); auto m = CCMenu::create(); m->setPosition({ 185.0f, CCDirector::sharedDirector()->getWinSize().height - 25.0f }); m->addChild(btn); this->addChild(m, 10); return true; }
    void onBtn(CCObject*) { auto p = GifPopup::create(); p->show(); }
    bool ccTouchBegan(CCTouch* t, CCEvent* e) {
        if (s_brushOn) { if (auto* ed = LevelEditorLayer::get()) paintBiomeAt(ed, ed->m_objectLayer->convertToNodeSpace(t->getLocation())); return true; }
        return EditorUI::ccTouchBegan(t, e);
    }
    void ccTouchMoved(CCTouch* t, CCEvent* e) {
        if (s_brushOn) { if (auto* ed = LevelEditorLayer::get()) paintBiomeAt(ed, ed->m_objectLayer->convertToNodeSpace(t->getLocation())); return; }
        EditorUI::ccTouchMoved(t, e);
    }
};
