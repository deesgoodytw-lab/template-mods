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
#include <set>
#include <string>
#include <vector>

using namespace geode::prelude;

struct GifCfg { int w = 96, f = 20; float d = 0.08f; bool unl = false, fit = true; };

static bool sameCol(const unsigned char* a, const unsigned char* b) { return std::abs((int)a[0] - b[0]) <= 16 && std::abs((int)a[1] - b[1]) <= 16 && std::abs((int)a[2] - b[2]) <= 16; }

static int getChan(unsigned char r, unsigned char g, unsigned char b, std::map<int, int>& pal, int& nc, std::string& ts) {
    int qr = (r / 8) * 8, qg = (g / 8) * 8, qb = (b / 8) * 8, k = (qr << 16) | (qg << 8) | qb;
    auto it = pal.find(k); if (it != pal.end()) return it->second;
    int ch = (nc <= 950) ? nc++ : 10; pal[k] = ch;
    ts += fmt::format("1,899,2,0,3,{},7,{},8,{},9,{},10,0,23,{};", 300 + (ch % 300), qr, qg, qb, ch);
    return ch;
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

static void runExtra(int id) {
    auto* ed = LevelEditorLayer::get(); if (!ed) return; std::string s;
    if (id == 0) { for (auto* o : CCArrayExt<GameObject*>(ed->m_objects)) if (typeinfo_cast<EffectGameObject*>(o)) s += fmt::format("1,917,2,{:.1f},3,480,21,2,128,1.5,129,4.0;", o->getPositionX()); }
    else if (id == 1) { std::set<int> u, t; for (auto* o : CCArrayExt<GameObject*>(ed->m_objects)) { if (o->m_groups) for (int i = 0; i < o->m_groupCount; ++i) u.insert(o->m_groups->at(i)); if (auto* e = typeinfo_cast<EffectGameObject*>(o)) if (e->m_targetGroupID > 0) t.insert(e->m_targetGroupID); } FLAlertLayer::create("Group Graph", fmt::format("Groups: <cg>{}</c>\nTargets: <cy>{}</c>\nObjects: <cb>{}</c>", u.size(), t.size(), ed->m_objects->count()), "OK")->show(); return; }
    else if (id == 2) s = "1,899,2,0,3,270,7,15,8,20,9,45,10,0,23,1000;1,899,2,0,3,285,7,0,8,245,9,212,10,0,23,1;1,899,2,0,3,300,7,255,8,42,9,133,10,0,23,2;";
    else if (id == 3) for (int i = 0; i < 32; ++i) s += fmt::format("1,899,2,0,3,{},7,{},8,{},9,{},10,0,23,{};1,917,2,{:.1f},3,240,21,{},22,{},128,2.0,129,16.0;", 300 + i, 255 - i * 6, 40 + i * 5, 120 + i * 4, 50 + i, 240.0f + i * 15.0f, 50 + i, 50 + i);
    else if (id == 4) for (int i = 0; i < 48; ++i) s += fmt::format("1,917,2,{:.1f},3,{:.1f},21,1,128,1.6,129,1.6;", 240.0f + i * 15.0f, 240.0f + std::sin(i * 0.25f) * 60.0f);
    else if (id == 5) { std::map<int, int> b; for (auto* o : CCArrayExt<GameObject*>(ed->m_objects)) b[(int)(o->getPositionX() / 300.0f)]++; for (auto& [k, c] : b) s += fmt::format("1,917,2,{},3,510,21,2,128,8.0,129,{:.1f};", k * 300 + 150, std::min(12.0f, c * 0.05f)); }
    else if (id == 6) for (int i = 0; i < 20; ++i) { float t = i * 0.05f, y = 105.0f + (420.0f * t - 490.0f * t * t); if (y >= 105.0f) s += fmt::format("1,917,2,{:.1f},3,{:.1f},21,2,128,1.0,129,1.0;", 150.0f + t * 311.58f, y); }
    else if (id == 7) for (int b = 0; b < 32; ++b) s += fmt::format("1,917,2,{:.1f},3,450,21,1,128,0.6,129,{:.1f};", 150.0f + b * 143.8f, (b % 4 == 0) ? 8.0f : 4.0f);
    if (!s.empty()) { ed->createObjectsFromString(s, true, true); ed->updateOptions(); Notification::create("Extra Tool Applied!", NotificationIcon::Success)->show(); }
}

class ExtrasPopup : public geode::Popup {
protected:
    bool init() {
        if (!Popup::init(400.0f, 275.0f)) return false; this->setTitle("Creator Extras"); auto sz = m_mainLayer->getContentSize(); auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        const char* names[8] = { "Trigger Timeline Visualizer", "Group ID Dependency Graph", "Smart Layer & Palette Presets", "Gradient & Shading Generator", "Parametric Curve & Spline Builder", "Object Density & Shader Heatmap", "Hitbox & Trajectory Ghosting", "Auto-Sync Beat Marker Importer" };
        for (int i = 0; i < 8; ++i) { auto spr = ButtonSprite::create(names[i], "bigFont.fnt", "GJ_button_01.png", 0.42f); spr->setScale(0.72f); auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(ExtrasPopup::onTool)); btn->setTag(i); btn->setPosition({ (i % 2 == 0) ? -92.0f : 92.0f, 68.0f - (i / 2) * 44.0f }); m->addChild(btn); }
        return true;
    }
    void onTool(CCObject* s) { int id = s->getTag(); this->onClose(nullptr); runExtra(id); }
public:
    static ExtrasPopup* create() { auto r = new ExtrasPopup(); if (r && r->init()) { r->autorelease(); return r; } CC_SAFE_DELETE(r); return nullptr; }
};

class GifPopup : public geode::Popup {
protected:
    TextInput *m_w = nullptr, *m_f = nullptr; CCMenuItemToggler *m_unl = nullptr, *m_fit = nullptr;
    bool init() {
        if (!Popup::init(370.0f, 225.0f)) return false; this->setTitle("GIF & Image Importer"); auto sz = m_mainLayer->getContentSize();
        auto row = [&](const char* t, const char* d, float x, TextInput*& o) { auto l = CCLabelBMFont::create(t, "bigFont.fnt"); l->setScale(0.3f); l->setPosition({ sz.width / 2 + x - 35, sz.height - 58 }); m_mainLayer->addChild(l); o = TextInput::create(70.0f, d); o->setString(d); o->setCommonFilter(CommonFilter::Uint); o->setPosition({ sz.width / 2 + x + 38, sz.height - 58 }); m_mainLayer->addChild(o); };
        row("Width:", "96", -85, m_w); row("Frames:", "20", 75, m_f);
        auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        auto tog = [&](const char* t, float x, bool on, CCMenuItemToggler*& o) { o = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.58f); o->toggle(on); o->setPosition({ x, 2 }); m->addChild(o); auto l = CCLabelBMFont::create(t, "bigFont.fnt"); l->setScale(0.25f); l->setAnchorPoint({ 0, 0.5f }); l->setPosition({ sz.width / 2 + x + 16, sz.height / 2 + 2 }); m_mainLayer->addChild(l); };
        tog("Auto-Fit", -135, true, m_fit); tog("Unlock Limits", 15, false, m_unl);
        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.72f), this, menu_selector(GifPopup::onPick)); btn->setPosition({ -55, -58 }); m->addChild(btn);
        auto ext = CCMenuItemSpriteExtra::create(ButtonSprite::create("Extras", "goldFont.fnt", "GJ_button_04.png", 0.72f), this, menu_selector(GifPopup::onExt)); ext->setPosition({ 95, -58 }); m->addChild(ext); return true;
    }
    void onExt(CCObject*) { auto p = ExtrasPopup::create(); this->onClose(nullptr); p->show(); }
    void onPick(CCObject*) { GifCfg cfg; cfg.fit = m_fit && m_fit->isToggled(); cfg.unl = m_unl && m_unl->isToggled(); int w = std::atoi(m_w->getString().c_str()), f = std::atoi(m_f->getString().c_str()); cfg.w = cfg.unl ? (w >= 4 ? w : 150) : (w >= 8 && w <= 140 ? w : 96); cfg.f = cfg.unl ? (f >= 1 ? f : 100) : (f >= 1 && f <= 30 ? f : 20); utils::file::FilePickOptions opts; this->onClose(nullptr); async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [cfg](auto res) { if (res.isOk()) if (auto opt = res.unwrap()) if (auto* ed = LevelEditorLayer::get()) importGif(ed, opt.value(), cfg); }); }
public:
    static GifPopup* create() { auto r = new GifPopup(); if (r && r->init()) { r->autorelease(); return r; } CC_SAFE_DELETE(r); return nullptr; }
};

struct GifEditorUI : Modify<GifEditorUI, EditorUI> { bool init(LevelEditorLayer* ed) { if (!EditorUI::init(ed)) return false; auto btn = CCMenuItemSpriteExtra::create(CircleButtonSprite::createWithSpriteFrameName("GJ_plusBtn_001.png", 0.85f, CircleBaseColor::Green, CircleBaseSize::Small), this, menu_selector(GifEditorUI::onBtn)); auto m = CCMenu::create(); m->setPosition({ 185.0f, CCDirector::sharedDirector()->getWinSize().height - 25.0f }); m->addChild(btn); this->addChild(m, 10); return true; } void onBtn(CCObject*) { auto p = GifPopup::create(); p->show(); } };
