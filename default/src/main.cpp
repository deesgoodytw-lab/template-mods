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
#include <string>
#include <vector>

using namespace geode::prelude;

struct GifCfg { int w = 110, f = 24; };

static bool sameCol(const unsigned char* a, const unsigned char* b) {
    return std::abs((int)a[0] - b[0]) <= 14 && std::abs((int)a[1] - b[1]) <= 14 && std::abs((int)a[2] - b[2]) <= 14;
}

static int getChan(unsigned char r, unsigned char g, unsigned char b, std::map<int, int>& pal, int& nc, std::string& ts) {
    int qr = (r / 6) * 6, qg = (g / 6) * 6, qb = (b / 6) * 6;
    int k = (qr << 16) | (qg << 8) | qb;
    auto it = pal.find(k);
    if (it != pal.end()) return it->second;
    int ch = (nc <= 890) ? nc++ : 10;
    pal[k] = ch;
    float tx = 2.0f + (ch % 20) * 0.5f;
    ts += fmt::format("1,899,2,{:.1f},3,{},7,{},8,{},9,{},10,0,23,{};", tx, 300 + (ch % 300), qr, qg, qb, ch);
    return ch;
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

    int outW = std::max(1, cfg.w);
    int outH = std::max(1, (int)std::round((float)h * ((float)outW / w)));
    int totF = std::min(n, std::max(1, cfg.f));

    float bs = std::min(0.45f, 22.0f / (float)outW);
    float st = 29.8f * bs;
    float s9 = bs * 4.0f;
    size_t stride = (size_t)w * h * 4;
    int nc = 10;
    std::map<int, int> pal;
    std::string lvl;
    std::vector<unsigned char> grid((size_t)outW * outH * 4);
    std::vector<unsigned char> vis((size_t)outW * outH);

    for (int i = 0; i < totF; ++i) {
        int fg = 100 + i;
        const unsigned char* ptr = data + (i * stride);
        float frameDelay = (dly && dly[i] > 0) ? std::clamp(dly[i] / 100.0f, 0.02f, 2.0f) : 0.07f;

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
                size_t gIdx = ((size_t)y * outW + x) * 4;
                grid[gIdx] = cnt ? sr / cnt : 0;
                grid[gIdx + 1] = cnt ? sg / cnt : 0;
                grid[gIdx + 2] = cnt ? sb / cnt : 0;
                grid[gIdx + 3] = cnt ? sa / cnt : 0;
            }
        }

        std::fill(vis.begin(), vis.end(), 0);
        for (int y = 0; y < outH; ++y) {
            for (int x = 0; x < outW; ++x) {
                size_t cell = (size_t)y * outW + x;
                if (vis[cell] || grid[cell * 4 + 3] < 100) continue;
                const unsigned char* baseCol = &grid[cell * 4];

                int sz = 1;
                while (x + sz < outW && y + sz < outH) {
                    bool ok = true;
                    for (int d = 0; d <= sz; ++d) {
                        size_t c1 = (size_t)(y + sz) * outW + (x + d);
                        size_t c2 = (size_t)(y + d) * outW + (x + sz);
                        if (vis[c1] || vis[c2] || grid[c1 * 4 + 3] < 100 || grid[c2 * 4 + 3] < 100 ||
                            !sameCol(baseCol, &grid[c1 * 4]) || !sameCol(baseCol, &grid[c2 * 4])) {
                            ok = false;
                            break;
                        }
                    }
                    if (!ok) break;
                    ++sz;
                }

                for (int dy = 0; dy < sz; ++dy)
                    for (int dx = 0; dx < sz; ++dx)
                        vis[(size_t)(y + dy) * outW + (x + dx)] = 1;

                int ch = getChan(baseCol[0], baseCol[1], baseCol[2], pal, nc, lvl);
                float uScale = s9 * sz * 1.02f;
                lvl += fmt::format(
                    "1,917,2,{:.2f},3,{:.2f},21,{},22,{},32,{:.3f}{};",
                    210.0f + (x + (sz - 1) * 0.5f) * st,
                    135.0f + (outH - 1 - (y + (sz - 1) * 0.5f)) * st,
                    ch, ch,
                    uScale,
                    (totF > 1) ? fmt::format(",57,{}", fg) : ""
                );
            }
        }

        if (totF > 1) {
            int sg = 300 + i, pf = 100 + (i == 0 ? totF - 1 : i - 1), ns = 300 + ((i + 1) % totF);
            float cx = 120.0f + i * 20.0f;
            if (i > 0) lvl += fmt::format("1,1049,2,30,3,{},51,{},56,0;", 300 + i * 12, fg);
            lvl += fmt::format(
                "1,1049,2,{:.1f},3,360,51,{},56,1,57,{},62,1,87,1;"
                "1,1049,2,{:.1f},3,390,51,{},56,0,57,{},62,1,87,1;"
                "1,1268,2,{:.1f},3,420,51,{},63,{:.3f},57,{},62,1,87,1;",
                cx, fg, sg, cx, pf, sg, cx, ns, frameDelay, sg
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
class GifPopup : public geode::Popup {
protected:
    TextInput *m_w = nullptr, *m_f = nullptr;

    bool init() {
        if (!Popup::init(350.0f, 185.0f)) return false;
        this->setTitle("GIF & Image Importer");
        auto sz = m_mainLayer->getContentSize();

        auto row = [&](const char* t, const char* d, float x, TextInput*& o) {
            auto l = CCLabelBMFont::create(t, "bigFont.fnt");
            l->setScale(0.32f);
            l->setPosition({ sz.width / 2 + x - 38, sz.height - 62 });
            m_mainLayer->addChild(l);
            o = TextInput::create(75.0f, d);
            o->setString(d);
            o->setCommonFilter(CommonFilter::Uint);
            o->setMaxCharCount(6);
            o->setPosition({ sz.width / 2 + x + 38, sz.height - 62 });
            m_mainLayer->addChild(o);
        };
        row("Width:", "110", -82, m_w);
        row("Frames:", "24", 78, m_f);

        auto m = CCMenu::create();
        m->setPosition({ sz.width / 2, sz.height / 2 });
        m_mainLayer->addChild(m);

        auto btn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.78f),
            this,
            menu_selector(GifPopup::onPick)
        );
        btn->setPosition({ 0, -38 });
        m->addChild(btn);
        return true;
    }

    void onPick(CCObject*) {
        GifCfg cfg;
        int w = std::atoi(m_w->getString().c_str());
        int f = std::atoi(m_f->getString().c_str());
        cfg.w = (w >= 1) ? w : 110;
        cfg.f = (f >= 1) ? f : 24;

        utils::file::FilePickOptions opts;
        this->onClose(nullptr);
        async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [cfg](auto res) {
            if (res.isOk()) {
                if (auto opt = res.unwrap()) {
                    if (auto* ed = LevelEditorLayer::get()) importGif(ed, opt.value(), cfg);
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
        auto btn = CCMenuItemSpriteExtra::create(
            CircleButtonSprite::createWithSpriteFrameName("GJ_plusBtn_001.png", 0.85f, CircleBaseColor::Green, CircleBaseSize::Small),
            this,
            menu_selector(GifEditorUI::onBtn)
        );
        auto m = CCMenu::create();
        m->setPosition({ 185.0f, CCDirector::sharedDirector()->getWinSize().height - 25.0f });
        m->addChild(btn);
        this->addChild(m, 10);
        return true;
    }
    void onBtn(CCObject*) { GifPopup::create()->show(); }
};
