#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/file.hpp>
#include <Geode/utils/web.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <map>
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
static void sendGroqChat(std::string key, std::string model, std::string prompt) {
    std::vector<matjson::Value> msgs;
    msgs.push_back(matjson::makeObject({ { "role", "system" }, { "content",
        "You are a Geometry Dash level-string generator. Output ONLY valid GD objects separated by semicolons, NO markdown, NO explanation. "
        "Use solid blocks (ID 917: 1,917,2,x,3,y,21,chan,22,chan,128,sx,129,sy,57,grp;), Color triggers at X=0 (ID 899: 1,899,2,0,3,y,7,r,8,g,9,b,23,chan;), "
        "Move triggers (ID 901: 1,901,2,x,3,y,51,grp,28,dx,29,dy,10,dur,30,1;), Rotate triggers (ID 1346: 1,1346,2,x,3,y,51,grp,68,deg,10,dur;), and Spawn loops (ID 1268). "
        "Build around X=240..650, Y=120..360 using channels 10..40 and groups 10..40. Example: "
        "1,899,2,0,3,270,7,0,8,255,9,220,23,10;1,917,2,300,3,210,21,10,22,10,128,4,129,4,57,10;1,901,2,240,3,330,51,10,28,120,29,60,10,1.5,30,4;" } }));
    msgs.push_back(matjson::makeObject({ { "role", "user" }, { "content", "Build an animated GD scene for: " + prompt } }));
    matjson::Value body = matjson::makeObject({ { "model", model }, { "messages", msgs }, { "temperature", 0.4 }, { "max_tokens", 2048 } });
    std::string url = fmt::format("https://api.{}.com/openai/v1/chat/completions", "groq");
    auto req = web::WebRequest();
    req.header("Authorization", "Bearer " + key);
    req.header("Content-Type", "application/json");
    req.bodyJSON(body);
    async::spawn(req.post(url), [model](web::WebResponse res) {
        if (!res.ok()) {
            std::string err = res.string().unwrapOr("No response body");
            FLAlertLayer::create(fmt::format("Groq Error {}", res.code()).c_str(), err.substr(0, 220), "OK")->show();
            return;
        }
        auto j = res.json(); if (!j.isOk()) return;
        auto txt = j.unwrap()["choices"][0]["message"]["content"].asString();
        if (!txt.isOk()) return;
        std::string raw = txt.unwrap(), clean;
        if (auto th = raw.find("</think>"); th != std::string::npos) raw = raw.substr(th + 8);
        for (size_t p = 0; (p = raw.find("1,", p)) != std::string::npos; ) {
            size_t end = raw.find(';', p); if (end == std::string::npos) break;
            std::string seg = raw.substr(p, end - p + 1);
            if (seg.find(",2,") != std::string::npos && seg.find(",3,") != std::string::npos) clean += seg;
            p = end + 1;
        }
        if (clean.empty()) {
            FLAlertLayer::create("AI Output Debug", raw.substr(0, 240), "OK")->show();
            return;
        }
        if (auto* ed = LevelEditorLayer::get()) { ed->createObjectsFromString(clean, true, true); ed->updateOptions(); Notification::create(fmt::format("Built with {}!", model), NotificationIcon::Success)->show(); }
    });
}

static void generateGroqAnim(std::string key, std::string prompt) {
    key.erase(std::remove_if(key.begin(), key.end(), [](unsigned char c) { return std::isspace(c); }), key.end());
    if (key.empty() || prompt.empty()) { Notification::create("Enter Groq API key & prompt!", NotificationIcon::Warning)->show(); return; }
    Mod::get()->setSavedValue("groq_key", key);
    Notification::create("Groq AI picking best model...", NotificationIcon::Info)->show();
    std::string mUrl = fmt::format("https://api.{}.com/openai/v1/models", "groq");
    auto req = web::WebRequest();
    req.header("Authorization", "Bearer " + key);
    async::spawn(req.get(mUrl), [key, prompt](web::WebResponse res) {
        if (!res.ok()) {
            std::string err = res.string().unwrapOr("No response body");
            FLAlertLayer::create(fmt::format("Groq Auth Error {}", res.code()).c_str(), err.substr(0, 220), "OK")->show();
            return;
        }
        std::string chosen, fallback;
        if (auto j = res.json(); j.isOk()) {
            if (auto arr = j.unwrap()["data"].asArray(); arr.isOk()) {
                for (auto& item : arr.unwrap()) {
                    auto idRes = item["id"].asString(); if (!idRes.isOk()) continue;
                    std::string id = idRes.unwrap();
                    if (id.find("whisper") != std::string::npos || id.find("guard") != std::string::npos || id.find("tts") != std::string::npos || id.find("safeguard") != std::string::npos) continue;
                    fallback = id;
                    if (id.find("qwen") != std::string::npos || id.find("70b") != std::string::npos || id.find("gpt-oss") != std::string::npos || id.find("deepseek") != std::string::npos || id.find("kimi") != std::string::npos) { chosen = id; break; }
                }
            }
        }
        if (chosen.empty()) chosen = fallback;
        if (chosen.empty()) { Notification::create("No active text models on key!", NotificationIcon::Error)->show(); return; }
        sendGroqChat(key, chosen, prompt);
    });
}
class GifPopup : public geode::Popup {
protected:
    TextInput *m_w = nullptr, *m_f = nullptr, *m_key = nullptr, *m_prm = nullptr; CCMenuItemToggler *m_unl = nullptr, *m_fit = nullptr;
    bool init() {
        if (!Popup::init(390.0f, 275.0f)) return false;
        this->setTitle("GIF Importer + Groq AI"); auto sz = m_mainLayer->getContentSize();
        m_key = TextInput::create(330.0f, "Paste Groq API Key (gsk_...)");
        m_key->setCommonFilter(CommonFilter::Any); m_key->setMaxCharCount(120);
        m_key->setString(Mod::get()->getSavedValue<std::string>("groq_key", ""));
        m_key->setPosition({ sz.width / 2, sz.height - 48 }); m_mainLayer->addChild(m_key);
        m_prm = TextInput::create(330.0f, "AI Prompt (e.g. laser fight scene, neon vortex)...");
        m_prm->setCommonFilter(CommonFilter::Any); m_prm->setMaxCharCount(200);
        m_prm->setPosition({ sz.width / 2, sz.height - 82 }); m_mainLayer->addChild(m_prm);
        auto row = [&](const char* t, const char* d, float x, TextInput*& o) { auto l = CCLabelBMFont::create(t, "bigFont.fnt"); l->setScale(0.28f); l->setPosition({ sz.width / 2 + x - 35, sz.height - 118 }); m_mainLayer->addChild(l); o = TextInput::create(65.0f, d); o->setString(d); o->setCommonFilter(CommonFilter::Uint); o->setPosition({ sz.width / 2 + x + 38, sz.height - 118 }); m_mainLayer->addChild(o); };
        row("Width:", "96", -85, m_w); row("Frames:", "20", 75, m_f);
        auto m = CCMenu::create(); m->setPosition({ sz.width / 2, sz.height / 2 }); m_mainLayer->addChild(m);
        auto tog = [&](const char* t, float x, bool on, CCMenuItemToggler*& o) { o = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.56f); o->toggle(on); o->setPosition({ x, -16 }); m->addChild(o); auto l = CCLabelBMFont::create(t, "bigFont.fnt"); l->setScale(0.24f); l->setAnchorPoint({ 0, 0.5f }); l->setPosition({ sz.width / 2 + x + 16, sz.height / 2 - 16 }); m_mainLayer->addChild(l); };
        tog("Auto-Fit", -135, true, m_fit); tog("Unlock Limits", 15, false, m_unl);
        auto aiBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Groq AI Build", "goldFont.fnt", "GJ_button_02.png", 0.68f), this, menu_selector(GifPopup::onGroq)); aiBtn->setPosition({ -82, -78 }); m->addChild(aiBtn);
        auto btn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.68f), this, menu_selector(GifPopup::onPick)); btn->setPosition({ 82, -78 }); m->addChild(btn); return true;
    }
    void onGroq(CCObject*) { std::string k = m_key->getString(), p = m_prm->getString(); this->onClose(nullptr); generateGroqAnim(k, p); }
    void onPick(CCObject*) { GifCfg cfg; cfg.fit = m_fit && m_fit->isToggled(); cfg.unl = m_unl && m_unl->isToggled(); int w = std::atoi(m_w->getString().c_str()), f = std::atoi(m_f->getString().c_str()); cfg.w = cfg.unl ? (w >= 4 ? w : 150) : (w >= 8 && w <= 140 ? w : 96); cfg.f = cfg.unl ? (f >= 1 ? f : 100) : (f >= 1 && f <= 30 ? f : 20); utils::file::FilePickOptions opts; this->onClose(nullptr); async::spawn(utils::file::pick(utils::file::PickMode::OpenFile, opts), [cfg](auto res) { if (res.isOk()) if (auto opt = res.unwrap()) if (auto* ed = LevelEditorLayer::get()) importGif(ed, opt.value(), cfg); }); }
public:
    static GifPopup* create() { auto r = new GifPopup(); if (r && r->init()) { r->autorelease(); return r; } CC_SAFE_DELETE(r); return nullptr; }
};

struct GifEditorUI : Modify<GifEditorUI, EditorUI> {
    bool init(LevelEditorLayer* ed) { if (!EditorUI::init(ed)) return false; auto btn = CCMenuItemSpriteExtra::create(CircleButtonSprite::createWithSpriteFrameName("GJ_plusBtn_001.png", 0.85f, CircleBaseColor::Green, CircleBaseSize::Small), this, menu_selector(GifEditorUI::onBtn)); auto m = CCMenu::create(); m->setPosition({ 185.0f, CCDirector::sharedDirector()->getWinSize().height - 25.0f }); m->addChild(btn); this->addChild(m, 10); return true; }
    void onBtn(CCObject*) { auto p = GifPopup::create(); p->show(); }
};
