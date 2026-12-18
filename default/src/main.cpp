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
    int width = 48, frames = 24;
    float delay = 0.08f, scale = 0.4f;
    bool unlock = false, nativeRes = false, autoFit = true;
};

static int getColorChan(LevelEditorLayer* ed, unsigned char r, unsigned char g, unsigned char b, std::map<int, int>& pal, int& nextChan) {
    int qr = (r / 8) * 8, qg = (g / 8) * 8, qb = (b / 8) * 8;
    int key = (qr << 16) | (qg << 8) | qb;
    auto it = pal.find(key);
    if (it != pal.end()) return it->second;

    int chan = (nextChan <= 950) ? nextChan++ : 10;
    pal[key] = chan;

    if (ed->m_levelSettings && ed->m_levelSettings->m_effectManager) {
        if (auto* ca = ed->m_levelSettings->m_effectManager->getColorAction(chan)) {
            ca->m_fromColor = { (unsigned char)qr, (unsigned char)qg, (unsigned char)qb };
            ca->m_toColor = { (unsigned char)qr, (unsigned char)qg, (unsigned char)qb };
            ca->m_fromOpacity = 1.0f;
            ca->m_toOpacity = 1.0f;
        }
    }
    return chan;
}

static void setupSpawnTrigger(EffectGameObject* trig, int targetGrp, float delay, int selfGrp) {
    if (!trig) return;
    trig->m_targetGroupID = targetGrp;
    trig->m_spawnDelay = delay;
    trig->m_isSpawnTriggered = true;
    trig->m_isMultiTriggered = true;
    trig->addToGroup(selfGrp);
}

static void setupToggleTrigger(EffectGameObject* trig, int targetGrp, bool activate, int selfGrp) {
    if (!trig) return;
    trig->m_targetGroupID = targetGrp;
    trig->m_activateGroup = activate;
    trig->m_isSpawnTriggered = true;
    trig->m_isMultiTriggered = true;
    if (selfGrp > 0) trig->addToGroup(selfGrp);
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
        // Auto-calculate ideal pixel grid (e.g., 48 px wide on mobile, 96 px wide if unlocked)
        outW = cfg.unlock ? 96 : 48;
        outH = std::max(1, (int)std::round((float)h * ((float)outW / w)));
    } else if (!cfg.nativeRes) {
        outW = std::clamp(cfg.width, 8, cfg.unlock ? 512 : 64);
        outH = std::max(1, (int)std::round((float)h * ((float)outW / w)));
    }

    int totalF = cfg.unlock ? n : std::min(n, std::clamp(cfg.frames, 1, 45));
    // Slight overlap (28.5 instead of 30.0) eliminates all gaps between pixel blocks
    float step = 28.5f * cfg.scale;
    size_t stride = (size_t)w * h * 4;
    int placed = 0;

    std::map<int, int> pal;
    int nextChan = 10;

    // Group IDs:
    // Frame visuals: 100 .. 100 + totalF - 1
    // Frame loop steps: 300 .. 300 + totalF - 1
    int baseFrameGrp = 100;
    int baseStepGrp = 300;

    for (int i = 0; i < totalF; ++i) {
        int frameGrp = baseFrameGrp + i;
        const unsigned char* ptr = data + (i * stride);

        for (int y = 0; y < outH; ++y) {
            int sy = cfg.nativeRes ? y : std::min(h - 1, (int)(((float)y / outH) * h));
            for (int x = 0; x < outW; ++x) {
                int sx = cfg.nativeRes ? x : std::min(w - 1, (int)(((float)x / outW) * w));
                size_t idx = ((size_t)sy * w + sx) * 4;
                if (ptr[idx + 3] < 100) continue;

                int chan = getColorChan(ed, ptr[idx], ptr[idx + 1], ptr[idx + 2], pal, nextChan);

                // Object 211 is a solid filled square block
                if (auto* obj = ed->createObject(211, { 240.0f + x * step, 150.0f + (outH - 1 - y) * step }, false)) {
                    obj->setScale(cfg.scale);
                    obj->m_zLayer = ZLayer::B2;
                    if (obj->m_baseColor) obj->m_baseColor->m_colorID = chan;
                    if (totalF > 1) obj->addToGroup(frameGrp);
                    ++placed;
                }
            }
        }

        // Build Infinite Spawn-Trigger Animation Loop
        if (totalF > 1) {
            int stepGrp = baseStepGrp + i;
            int prevFrameGrp = baseFrameGrp + ((i == 0) ? (totalF - 1) : (i - 1));
            int nextStepGrp = baseStepGrp + ((i + 1) % totalF);
            float colX = 120.0f + (i * 20.0f);

            // 1. Hide frames 1..N-1 right at level start (X = 30, non-spawn triggered)
            if (i > 0) {
                if (auto* initHide = static_cast<EffectGameObject*>(ed->createObject(1049, { 30.0f, 300.0f + i * 12.0f }, false))) {
                    initHide->m_targetGroupID = frameGrp;
                    initHide->m_activateGroup = false;
                }
            }

            // 2. When stepGrp fires: show current frame, hide previous frame, and spawn next step after delay!
            setupToggleTrigger(static_cast<EffectGameObject*>(ed->createObject(1049, { colX, 360.0f }, false)), frameGrp, true, stepGrp);
            setupToggleTrigger(static_cast<EffectGameObject*>(ed->createObject(1049, { colX, 390.0f }, false)), prevFrameGrp, false, stepGrp);
            setupSpawnTrigger(static_cast<EffectGameObject*>(ed->createObject(1268, { colX, 420.0f }, false)), nextStepGrp, cfg.delay, stepGrp);
        }
    }

    // Kick off infinite loop at X = 60 by spawning Step 0 (Group 300)
    if (totalF > 1) {
        if (auto* starter = static_cast<EffectGameObject*>(ed->createObject(1268, { 60.0f, 360.0f }, false))) {
            starter->m_targetGroupID = baseStepGrp;
            starter->m_spawnDelay = 0.0f;
        }
    }

    if (delays) stbi_image_free(delays);
    stbi_image_free(data);
    ed->updateOptions();
    Notification::create(fmt::format("Built {}x{} ({} frames, Infinite Loop)!", outW, outH, totalF), NotificationIcon::Success)->show();
}

class GifPopup : public geode::Popup {
protected:
    TextInput *m_w = nullptr, *m_f = nullptr, *m_fps = nullptr;
    CCMenuItemToggler *m_unl = nullptr, *m_nat = nullptr, *m_fit = nullptr;

    bool init() {
        if (!Popup::init(370.0f, 255.0f)) return false;
        this->setTitle("GIF & Image Importer");
        auto sz = m_mainLayer->getContentSize();
        auto addRow = [&](const char* txt, const char* def, float y, TextInput*& out) {
            auto lbl = CCLabelBMFont::create(txt, "bigFont.fnt");
            lbl->setScale(0.32f); lbl->setPosition({ sz.width / 2 - 75, y }); m_mainLayer->addChild(lbl);
            out = TextInput::create(90.0f, def); out->setString(def); out->setCommonFilter(CommonFilter::Uint);
            out->setPosition({ sz.width / 2 + 75, y }); m_mainLayer->addChild(out);
        };
        addRow("Custom Width (px):", "48", sz.height - 50, m_w);
        addRow("Max Frames:", "24", sz.height - 82, m_f);
        addRow("FPS Speed:", "12", sz.height - 114, m_fps);

        auto menu = CCMenu::create();
        menu->setPosition({ sz.width / 2, sz.height / 2 });
        m_mainLayer->addChild(menu);

        // Toggle 1: Auto-Fit Pixels (Checked by default)
        m_fit = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.6f);
        m_fit->toggle(true);
        m_fit->setPosition({ -145, -24 }); menu->addChild(m_fit);
        auto l0 = CCLabelBMFont::create("Auto-Fit Pixels", "bigFont.fnt");
        l0->setScale(0.25f); l0->setAnchorPoint({ 0, 0.5f }); l0->setPosition({ sz.width / 2 - 128, sz.height / 2 - 24 }); m_mainLayer->addChild(l0);

        // Toggle 2: Unlock Limits (PC)
        m_unl = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.6f);
        m_unl->setPosition({ -25, -24 }); menu->addChild(m_unl);
        auto l1 = CCLabelBMFont::create("Unlock Limits", "bigFont.fnt");
        l1->setScale(0.25f); l1->setAnchorPoint({ 0, 0.5f }); l1->setPosition({ sz.width / 2 - 8, sz.height / 2 - 24 }); m_mainLayer->addChild(l1);

        // Toggle 3: Native Res
        m_nat = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.6f);
        m_nat->setPosition({ 85, -24 }); menu->addChild(m_nat);
        auto l2 = CCLabelBMFont::create("Native Res", "bigFont.fnt");
        l2->setScale(0.25f); l2->setAnchorPoint({ 0, 0.5f }); l2->setPosition({ sz.width / 2 + 102, sz.height / 2 - 24 }); m_mainLayer->addChild(l2);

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
        cfg.width = cfg.unlock ? (w >= 4 ? w : 96) : (w >= 8 && w <= 64 ? w : 48);
        cfg.frames = cfg.unlock ? (f >= 1 ? f : 120) : (f >= 1 && f <= 45 ? f : 24);
        cfg.delay = 1.0f / (float)(fps >= 1 && fps <= 60 ? fps : 12);

        utils::file::FilePickOptions opts;
