#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include <Geode/Geode.hpp>
#include <Geode/modify/CCHttpClient.hpp>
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

// Physics modes: 0 = PASS, 1 = SOLID, 2 = JELLY, 3 = BOUNCE, 4 = WOBBLE
struct GifCfg {
    int w = 96, f = 20;
    float spd = 1.0f;
    bool unl = false, fit = true, solidAll = false;
    std::map<int, int> colorPhys;
};

static int quantKey(unsigned char r, unsigned char g, unsigned char b) {
    int qr = (r / 12) * 12, qg = (g / 12) * 12, qb = (b / 12) * 12;
    return (qr << 16) | (qg << 8) | qb;
}

static int slotForKey(int k) {
    return (int)(((unsigned int)k * 2654435761u) % 12u);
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

static int getPhysForColor(int k, const GifCfg& cfg, int& slotOut) {
    if (cfg.solidAll) { slotOut = -1; return 1; }
    if (cfg.colorPhys.empty()) { slotOut = -1; return 0; }
    int r = (k >> 16) & 255, g = (k >> 8) & 255, b = k & 255;
    int bestMode = 0, bestKey = 0, bestDist = 999999;
    for (auto const& [sk, mode] : cfg.colorPhys) {
        if (mode > 0) {
            int sr = (sk >> 16) & 255, sg = (sk >> 8) & 255, sb = sk & 255;
            int d = std::abs(r - sr) + std::abs(g - sg) + std::abs(b - sb);
            if (d <= 72 && d < bestDist) {
                bestDist = d;
                bestMode = mode;
                bestKey = sk;
            }
        }
    }
    slotOut = (bestMode > 0) ? slotForKey(bestKey) : -1;
    return bestMode;
}
static void appendSoftPhysicsTriggers(std::string& lvl, const GifCfg& cfg) {
    bool usedSlot[12] = { false };
    int idx = 0;
    for (auto const& [sk, mode] : cfg.colorPhys) {
        if (mode <= 1) continue;
        int slot = slotForKey(sk);
        if (usedSlot[slot]) continue;
        usedSlot[slot] = true;

        int pGrp = 951 + slot;
        int sGrp = 971 + slot;
        float tx = 60.0f + idx * 25.0f;

        if (mode == 2) {
            lvl += fmt::format(
                "1,1595,2,{:.1f},3,480,51,{},87,1;"
                "1,901,2,{:.1f},3,510,51,{},28,0,29,-6,10,0.12,30,1,57,{},62,1,87,1;"
                "1,901,2,{:.1f},3,540,51,{},28,0,29,6,10,0.35,30,6,57,{},62,1,87,1;",
                tx, sGrp, tx, pGrp, sGrp, tx + 4.0f, pGrp, sGrp
            );
        } else if (mode == 3) {
            lvl += fmt::format(
                "1,1595,2,{:.1f},3,480,51,{},87,1;"
                "1,901,2,{:.1f},3,510,51,{},28,0,29,12,10,0.14,30,6,57,{},62,1,87,1;"
                "1,901,2,{:.1f},3,540,51,{},28,0,29,-12,10,0.28,30,6,57,{},62,1,87,1;",
                tx, sGrp, tx, pGrp, sGrp, tx + 4.0f, pGrp, sGrp
            );
        } else if (mode == 4) {
            int loopA = 985 + (slot % 6) * 2;
            int loopB = loopA + 1;
            lvl += fmt::format(
                "1,1268,2,60,3,{},51,{},63,0;"
                "1,901,2,{:.1f},3,510,51,{},28,4,29,-3,10,0.45,30,1,57,{},62,1,87,1;"
                "1,1268,2,{:.1f},3,540,51,{},63,0.45,57,{},62,1,87,1;"
                "1,901,2,{:.1f},3,570,51,{},28,-4,29,3,10,0.45,30,1,57,{},62,1,87,1;"
                "1,1268,2,{:.1f},3,600,51,{},63,0.45,57,{},62,1,87,1;",
                480 + idx * 12, loopA,
                tx, pGrp, loopA, tx, loopB, loopA,
                tx + 8.0f, pGrp, loopB, tx + 8.0f, loopA, loopB
            );
        }
        ++idx;
    }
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

                int slot = -1;
                int physMode = getPhysForColor(quantKey(r, g, b), cfg, slot);
                int pGrp = (slot >= 0) ? (951 + slot) : 0;

                std::string grpStr;
                if (totF > 1 && pGrp > 0) grpStr = fmt::format(",57,{}.{}", fg, pGrp);
                else if (totF > 1) grpStr = fmt::format(",57,{}", fg);
                else if (pGrp > 0) grpStr = fmt::format(",57,{}", pGrp);

                lvl += fmt::format("1,917,2,{:.2f},3,{:.2f},21,{},22,{},128,{:.3f},129,{:.3f}{};", bx, by, ch, ch, s9 * run * 1.03f, s9 * 1.04f, grpStr);

                if (physMode > 0) {
                    std::string hitGrp = ",57,996";
                    if (totF > 1 && pGrp > 0) hitGrp = fmt::format(",57,{}.{}.996", fg, pGrp);
                    else if (totF > 1) hitGrp = fmt::format(",57,{}.996", fg);
                    else if (pGrp > 0) hitGrp = fmt::format(",57,{}.996", pGrp);
                    lvl += fmt::format("1,1,2,{:.2f},3,{:.2f},128,{:.3f},129,{:.3f}{};", bx, by, bs * run, bs, hitGrp);
                    if (physMode == 3 && (x % 3 == 0)) {
                        lvl += fmt::format("1,35,2,{:.2f},3,{:.2f},32,{:.3f}{};", bx, by + st * 0.55f, bs * 1.1f, hitGrp);
                    }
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
    if (!cfg.solidAll && !cfg.colorPhys.empty()) appendSoftPhysicsTriggers(lvl, cfg);
    if (dly) stbi_image_free(dly);
    stbi_image_free(data);

    ed->createObjectsFromString(lvl, true, true);
    ed->updateOptions();
    Notification::create(fmt::format("Built {}x{} ({} frames)!", outW, outH, totF), NotificationIcon::Success)->show();
}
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
    std::map<int, int> m_modes;

    bool init(const asp::fs::Path& path, GifCfg cfg, std::vector<int> colors) {
        if (!Popup::init(400.0f, 250.0f)) return false;
        m_path = path; m_cfg = cfg; m_colors = colors;
        this->setTitle("Tap Color: PASS / SOLID / JELLY / BOUNCE / WOBBLE");
        auto sz = m_mainLayer->getContentSize();

        auto m = CCMenu::create();
        m->setPosition({ sz.width / 2, sz.height / 2 });
        m_mainLayer->addChild(m);

        for (size_t i = 0; i < m_colors.size(); ++i) {
            int k = m_colors[i];
            m_modes[k] = 0;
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
            tag->setScale(0.20f);
            tag->setPosition({ 21.0f, 21.0f });
            tag->setTag(500);
            sq->addChild(tag);
        }

        auto buildBtn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Build Soft-Body GIF", "goldFont.fnt", "GJ_button_01.png", 0.68f),
            this, menu_selector(GifColorSelectPopup::onBuild)
        );
        buildBtn->setPosition({ 0, -86 });
        m->addChild(buildBtn);
        return true;
    }

    void onToggleColor(CCObject* sender) {
        auto* btn = static_cast<CCMenuItemSpriteExtra*>(sender);
        int idx = btn->getTag();
        if (idx < 0 || idx >= (int)m_colors.size()) return;
        int k = m_colors[idx];
        int nextMode = (m_modes[k] + 1) % 5;
        m_modes[k] = nextMode;
        const char* names[5] = { "PASS", "SOLID", "JELLY", "BOUNCE", "WOBBLE" };
        ccColor3B cols[5] = {
            { 255, 255, 255 },
            { 120, 255, 120 },
            { 80, 235, 255 },
            { 255, 140, 255 },
            { 255, 225, 90 }
        };
        if (auto* lbl = static_cast<CCLabelBMFont*>(btn->getNormalImage()->getChildByTag(500))) {
            lbl->setString(names[nextMode]);
            lbl->setColor(cols[nextMode]);
        }
    }

    void onBuild(CCObject*) {
        m_cfg.solidAll = false;
        m_cfg.colorPhys = m_modes;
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
    CCMenuItemToggler *m_unl = nullptr, *m_fit = nullptr, *m_sol = nullptr;

    bool init() {
        if (!Popup::init(420.0f, 250.0f)) return false;
        this->setTitle("GIF Importer & Soft-Body Physics");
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
            o = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.52f);
            o->toggle(on);
            o->setPosition({ x, 10 });
            m->addChild(o);
            auto l = CCLabelBMFont::create(t, "bigFont.fnt");
            l->setScale(0.22f);
            l->setAnchorPoint({ 0, 0.5f });
            l->setPosition({ sz.width / 2 + x + 14, sz.height / 2 + 10 });
            m_mainLayer->addChild(l);
        };
        tog("Auto-Fit", -180, true, m_fit);
        tog("Unlock", -55, false, m_unl);
        tog("All Solid", 65, false, m_sol);

        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.58f), this, menu_selector(GifPopup::onPick));
        btn->setPosition({ -92, -40 }); m->addChild(btn);

        auto colBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("GIF by Color", "goldFont.fnt", "GJ_button_02.png", 0.58f), this, menu_selector(GifPopup::onPickColor));
        colBtn->setPosition({ 94, -40 }); m->addChild(colBtn);

        auto trBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("GDPS / Share", "goldFont.fnt", "GJ_button_04.png", 0.52f), this, menu_selector(GifPopup::onTools));
        trBtn->setPosition({ 0, -90 }); m->addChild(trBtn);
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

    void onTools(CCObject*) { this->onClose(nullptr); ToolsPopup::create()->show(); }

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
