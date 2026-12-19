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

struct GifCfg { int w = 96, f = 20; float d = 0.08f; bool unl = false, fit = true; };
static int s_nextChan = 10;
static int s_nextGrp = 100;
static float s_nextX = 210.0f;
static std::map<int, int> s_globalPal;

static bool sameCol(const unsigned char* a, const unsigned char* b) { return std::abs((int)a[0] - b[0]) <= 16 && std::abs((int)a[1] - b[1]) <= 16 && std::abs((int)a[2] - b[2]) <= 16; }

static int getChan(unsigned char r, unsigned char g, unsigned char b, std::string& ts) {
    int qr = (r / 8) * 8, qg = (g / 8) * 8, qb = (b / 8) * 8, k = (qr << 16) | (qg << 8) | qb;
    auto it = s_globalPal.find(k); if (it != s_globalPal.end()) return it->second;
    int ch = (s_nextChan <= 950) ? s_nextChan++ : 10; s_globalPal[k] = ch;
    ts += fmt::format("1,899,2,0,3,{},7,{},8,{},9,{},10,0,23,{};", 300 + (ch % 300), qr, qg, qb, ch);
    return ch;
}

static void importGif(LevelEditorLayer* ed, const asp::fs::Path& path, const GifCfg& cfg) {
    if (!ed) return;
    if (ed->m_objects->count() == 0) { s_nextChan = 10; s_nextGrp = 100; s_nextX = 210.0f; s_globalPal.clear(); }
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
    size_t stride = (size_t)w * h * 4;
    int baseFg = s_nextGrp, baseSg = s_nextGrp + totF + 2, loopGrp = baseSg + totF + 1;
    float baseX = s_nextX, gifW = outW * st;
    std::string lvl; std::vector<unsigned char> row(outW * 4);

    for (int i = 0; i < totF; ++i) {
        int fg = baseFg + i; const unsigned char* ptr = data + (i * stride);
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
                int ch = getChan(row[x * 4], row[x * 4 + 1], row[x * 4 + 2], lvl);
                lvl += fmt::format("1,917,2,{:.2f},3,{:.2f},21,{},22,{},128,{:.3f},129,{:.3f}{};", baseX + (x + (run - 1) * 0.5f) * st, 135.0f + (outH - 1 - y) * st, ch, ch, s9 * run * 1.03f, s9 * 1.04f, (totF > 1) ? fmt::format(",57,{}", fg) : "");
                x += run;
            }
        }
        if (totF > 1) {
            int sg = baseSg + i, pf = baseFg + (i == 0 ? totF - 1 : i - 1), ns = baseSg + ((i + 1) % totF);
            float cx = baseX + (i % 16) * 14.0f;
            if (i > 0) lvl += fmt::format("1,1049,2,30,3,{},51,{},56,0;", 300 + (fg % 250) * 6, fg);
            lvl += fmt::format("1,1049,2,{:.1f},3,360,51,{},56,1,57,{}.{},62,1,87,1;1,1049,2,{:.1f},3,390,51,{},56,0,57,{}.{},62,1,87,1;1,1268,2,{:.1f},3,420,51,{},63,{:.3f},57,{}.{},62,1,87,1;", cx, fg, sg, loopGrp, cx, pf, sg, loopGrp, cx, ns, cfg.d, sg, loopGrp);
        }
    }
    if (totF > 1) {
        float enterX = std::max(45.0f, baseX - 180.0f), exitX = baseX + gifW + 180.0f;
        lvl += fmt::format("1,1268,2,{:.1f},3,330,51,{},63,0,87,1;1,1616,2,{:.1f},3,330,51,{},87,1;", enterX, baseSg, exitX, loopGrp);
        s_nextGrp = loopGrp + 5;
    }
    s_nextX += gifW + 380.0f;
    if (dly) stbi_image_free(dly); stbi_image_free(data);
    ed->createObjectsFromString(lvl, true, true); ed->updateOptions();
    Notification::create(fmt::format("Built {}x{} ({} frames)!", outW, outH, totF), NotificationIcon::Success)->show();
}
class GifPopup : public geode::Popup {
protected:
    TextInput *m_w = nullptr, *m_f = nullptr; CCMenuItemToggler *m_unl = nullptr, *m_fit = nullptr;
    bool init() {
        if (!Popup::init(370.0f, 225.0f)) return false;
        this->setTitle("GIF & Image Importer"); auto sz = m_mainLayer->getContentSize();
        auto row = [&](const char* t, const char* d, float x, TextInput*& o) { auto l = CCLabelBMFont::create(t, "bigFont.fnt"); l->setScale(0.3f); l->setPosition({ sz.width / 2 + x - 35, sz.height - 58 }); m_mainLayer->addChild(l); o = TextInput::create(70.0f, d); o->setString(d); o->setCommonFilter(CommonFilter::Uint); o->setPosition({ sz.width / 2 + x + 38, sz.height - 58 }); m_mainLayer->addChild(o); };
        row("Width:", "96", -85, m_w); row("Frames:", "20", 75, m_f);
        auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        auto tog = [&](const char* t, float x, bool on, CCMenuItemToggler*& o) { o = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.58f); o->toggle(on); o->setPosition({ x, 2 }); m->addChild(o); auto l = CCLabelBMFont::create(t, "bigFont.fnt"); l->setScale(0.25f); l->setAnchorPoint({ 0, 0.5f }); l->setPosition({ sz.width / 2 + x + 16, sz.height / 2 + 2 }); m_mainLayer->addChild(l); };
        tog("Auto-Fit", -135, true, m_fit); tog("Unlock Limits", 15, false, m_unl);
        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.72f), this, menu_selector(GifPopup::onPick)); btn->setPosition({ 0, -58 }); m->addChild(btn); return true;
    }
    void onPick(CCObject*) { GifCfg cfg; cfg.fit = m_fit && m_fit->isToggled(); cfg.unl = m_unl && m_unl->isToggled(); int w = std::atoi(m_w->getString().c_str()), f = std::atoi(m_f->getString().c_str()); cfg.w = cfg.unl ? (w >= 4 ? w : 150) : (w >= 8 && w <= 140 ? w : 96); cfg.f = cfg.unl ? (f >= 1 ? f : 100) : (f >= 1 && f <= 30 ? f : 20); utils::file::FilePickOptions opts; this->onClose(nullptr); async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [cfg](auto res) { if (res.isOk()) if (auto opt = res.unwrap()) if (auto* ed = LevelEditorLayer::get()) importGif(ed, opt.value(), cfg); }); }
public:
    static GifPopup* create() { auto r = new GifPopup(); if (r && r->init()) { r->autorelease(); return r; } CC_SAFE_DELETE(r); return nullptr; }
};

struct GifEditorUI : Modify<GifEditorUI, EditorUI> {
    bool init(LevelEditorLayer* ed) { if (!EditorUI::init(ed)) return false; auto btn = CCMenuItemSpriteExtra::create(CircleButtonSprite::createWithSpriteFrameName("GJ_plusBtn_001.png", 0.85f, CircleBaseColor::Green, CircleBaseSize::Small), this, menu_selector(GifEditorUI::onBtn)); auto m = CCMenu::create(); m->setPosition({ 185.0f, CCDirector::sharedDirector()->getWinSize().height - 25.0f }); m->addChild(btn); this->addChild(m, 10); return true; }
    void onBtn(CCObject*) { auto p = GifPopup::create(); p->show(); }
};
