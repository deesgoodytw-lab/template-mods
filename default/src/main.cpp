#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include <Geode/Geode.hpp>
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
#include <set>
#include <string>
#include <vector>

using namespace geode::prelude;

struct GifCfg {
    int w = 96, f = 20;
    float spd = 1.0f;
    bool unl = false, fit = true, softAll = false;
    std::set<int> softKeys;
};

struct SoftNode {
    GameObject* obj = nullptr;
    CCPoint home = CCPoint{ 0.0f, 0.0f };
    CCPoint off = CCPoint{ 0.0f, 0.0f };
    CCPoint vel = CCPoint{ 0.0f, 0.0f };
    float baseScaleX = 1.0f;
    float baseScaleY = 1.0f;
    bool active = false;
};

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

static bool isKeySoft(int k, const GifCfg& cfg) {
    if (cfg.softAll) return true;
    if (cfg.softKeys.empty()) return false;
    int r = (k >> 16) & 255, g = (k >> 8) & 255, b = k & 255;
    for (int sk : cfg.softKeys) {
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

                bool soft = isKeySoft(quantKey(r, g, b), cfg);
                std::string grpStr;
                if (totF > 1 && soft) grpStr = fmt::format(",57,{}.951", fg);
                else if (totF > 1) grpStr = fmt::format(",57,{}", fg);
                else if (soft) grpStr = ",57,951";

                lvl += fmt::format("1,917,2,{:.2f},3,{:.2f},21,{},22,{},128,{:.3f},129,{:.3f}{};", bx, by, ch, ch, s9 * run * 1.03f, s9 * 1.04f, grpStr);

                if (soft) {
                    std::string hitGrp = (totF > 1) ? fmt::format(",57,{}.951.996", fg) : ",57,951.996";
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

struct SoftBodyPlayHook : Modify<SoftBodyPlayHook, PlayLayer> {
    struct Fields {
        std::vector<SoftNode> nodes;
    };

    bool init(GJGameLevel* lvl, bool dontCreateObjects) {
        if (!PlayLayer::init(lvl, dontCreateObjects)) return false;
        m_fields->nodes.clear();
        if (m_objects) {
            for (auto* obj : CCArrayExt<GameObject*>(m_objects)) {
                if (!obj || !obj->m_groups) continue;
                bool hasSoft = false;
                for (int i = 0; i < obj->m_groupCount; ++i) {
                    if ((*obj->m_groups)[i] == 951) { hasSoft = true; break; }
                }
                if (hasSoft) {
                    SoftNode sn;
                    sn.obj = obj;
                    sn.home = obj->getPosition();
                    sn.baseScaleX = obj->getScaleX();
                    sn.baseScaleY = obj->getScaleY();
                    m_fields->nodes.push_back(sn);
                }
            }
        }
        return true;
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
        if (m_fields->nodes.empty() || !m_player1) return;
        float step = std::min(dt, 0.033f);
        auto pPos = m_player1->getPosition();
        float pVy = (float)m_player1->m_yVelocity;
        const float radius = 64.0f;
        const float stiffness = 135.0f;
        const float damping = 0.84f;

        for (auto& n : m_fields->nodes) {
            if (!n.obj) continue;
            float dx = n.home.x - pPos.x;
            float dy = n.home.y - pPos.y;
            float distSq = dx * dx + dy * dy;
            if (distSq < radius * radius && distSq > 0.01f) {
                float dist = std::sqrt(distSq);
                float falloff = 1.0f - (dist / radius);
                float push = falloff * falloff * 520.0f;
                n.vel.x += (dx / dist) * push * step;
                n.vel.y += ((dy / dist) * push + pVy * 14.0f * falloff) * step;
            }
            n.vel.x += (-stiffness * n.off.x) * step;
            n.vel.y += (-stiffness * n.off.y) * step;
            n.vel.x *= damping;
            n.vel.y *= damping;
            n.off.x = std::clamp(n.off.x + n.vel.x * step, -18.0f, 18.0f);
            n.off.y = std::clamp(n.off.y + n.vel.y * step, -18.0f, 18.0f);

            if (std::abs(n.off.x) > 0.02f || std::abs(n.off.y) > 0.02f) {
                n.active = true;
                n.obj->setPosition({ n.home.x + n.off.x, n.home.y + n.off.y });
                float squish = std::clamp(std::abs(n.off.y) * 0.016f, 0.0f, 0.25f);
                n.obj->setScaleX(n.baseScaleX * (1.0f + squish));
                n.obj->setScaleY(n.baseScaleY * (1.0f - squish));
            } else if (n.active) {
                n.active = false;
                n.off = CCPoint{ 0.0f, 0.0f };
                n.vel = CCPoint{ 0.0f, 0.0f };
                n.obj->setPosition(n.home);
                n.obj->setScaleX(n.baseScaleX);
                n.obj->setScaleY(n.baseScaleY);
            }
        }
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

class GifSoftColorPopup : public geode::Popup {
protected:
    asp::fs::Path m_path;
    GifCfg m_cfg;
    std::vector<int> m_colors;
    std::set<int> m_softSelected;

    bool init(const asp::fs::Path& path, GifCfg cfg, std::vector<int> colors) {
        if (!Popup::init(400.0f, 245.0f)) return false;
        m_path = path; m_cfg = cfg; m_colors = colors;
        this->setTitle("Tap Colors to Make Soft-Body Jelly");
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
            auto btn = CCMenuItemSpriteExtra::create(sq, this, menu_selector(GifSoftColorPopup::onToggleColor));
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
            ButtonSprite::create("Build Soft-Body GIF", "goldFont.fnt", "GJ_button_01.png", 0.68f),
            this, menu_selector(GifSoftColorPopup::onBuild)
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
        bool isSoft = !m_softSelected.count(k);
        if (isSoft) m_softSelected.insert(k); else m_softSelected.erase(k);
        if (auto* lbl = static_cast<CCLabelBMFont*>(btn->getNormalImage()->getChildByTag(500))) {
            lbl->setString(isSoft ? "SOFT" : "PASS");
            lbl->setColor(isSoft ? ccColor3B{ 80, 240, 255 } : ccColor3B{ 255, 255, 255 });
        }
    }

    void onBuild(CCObject*) {
        m_cfg.softAll = false;
        m_cfg.softKeys = m_softSelected;
        auto p = m_path; auto c = m_cfg;
        this->onClose(nullptr);
        if (auto* ed = LevelEditorLayer::get()) importGif(ed, p, c);
    }

public:
    static GifSoftColorPopup* create(const asp::fs::Path& path, GifCfg cfg, std::vector<int> colors) {
        auto r = new GifSoftColorPopup();
        if (r && r->init(path, cfg, std::move(colors))) { r->autorelease(); return r; }
        CC_SAFE_DELETE(r);
        return nullptr;
    }
};
class GifPopup : public geode::Popup {
protected:
    TextInput *m_w = nullptr, *m_f = nullptr, *m_s = nullptr;
    CCMenuItemToggler *m_unl = nullptr, *m_fit = nullptr, *m_soft = nullptr;

    bool init() {
        if (!Popup::init(420.0f, 235.0f)) return false;
        this->setTitle("GIF & Soft-Body Importer");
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
            o->setPosition({ x, 6 });
            m->addChild(o);
            auto l = CCLabelBMFont::create(t, "bigFont.fnt");
            l->setScale(0.22f);
            l->setAnchorPoint({ 0, 0.5f });
            l->setPosition({ sz.width / 2 + x + 14, sz.height / 2 + 6 });
            m_mainLayer->addChild(l);
        };
        tog("Auto-Fit", -180, true, m_fit);
        tog("Unlock", -55, false, m_unl);
        tog("All Soft", 65, false, m_soft);

        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.58f), this, menu_selector(GifPopup::onPick));
        btn->setPosition({ -92, -55 }); m->addChild(btn);

        auto colBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Soft by Color", "goldFont.fnt", "GJ_button_02.png", 0.58f), this, menu_selector(GifPopup::onPickColor));
        colBtn->setPosition({ 94, -55 }); m->addChild(colBtn);
        return true;
    }

    GifCfg readCfg() {
        GifCfg cfg;
        cfg.fit = m_fit && m_fit->isToggled();
        cfg.unl = m_unl && m_unl->isToggled();
        cfg.softAll = m_soft && m_soft->isToggled();
        int w = std::atoi(m_w->getString().c_str());
        int f = std::atoi(m_f->getString().c_str());
        float s = std::atof(m_s->getString().c_str());
        cfg.w = cfg.unl ? (w >= 4 ? w : 150) : (w >= 8 && w <= 140 ? w : 96);
        cfg.f = cfg.unl ? (f >= 1 ? f : 100) : (f >= 1 && f <= 30 ? f : 20);
        cfg.spd = (s > 0.05f) ? s : 1.0f;
        return cfg;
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
