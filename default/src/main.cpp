#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <Geode/Geode.hpp>
#include <Geode/modify/EditorPauseLayer.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/file.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <vector>

using namespace geode::prelude;

struct GifImportSettings {
    int targetWidth = 32;
    int maxFrames = 24;
    float frameDelay = 0.08f;
    float pixelScale = 0.25f;
    int startGroup = 100;
    bool unlockLimits = false;
    bool fullNativeRes = false;
};

static void importGifToEditor(LevelEditorLayer* editor, const std::filesystem::path& filePath, const GifImportSettings& settings) {
    if (!editor) return;

    std::ifstream file(filePath, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        Notification::create("Could not open selected file!", NotificationIcon::Error)->show();
        return;
    }

    std::streamsize fileSize = file.tellg();
    file.seekg(0, std::ios::beg);
    std::vector<unsigned char> buffer(fileSize);
    if (!file.read(reinterpret_cast<char*>(buffer.data()), fileSize)) {
        Notification::create("Failed to read GIF data!", NotificationIcon::Error)->show();
        return;
    }

    int* delays = nullptr;
    int width = 0, height = 0, frames = 0, comp = 0;

    unsigned char* data = stbi_load_gif_from_memory(buffer.data(), static_cast<int>(buffer.size()), &delays, &width, &height, &frames, &comp, 4);
    if (!data) {
        data = stbi_load_from_memory(buffer.data(), static_cast<int>(buffer.size()), &width, &height, &comp, 4);
        frames = 1;
    }

    if (!data || width <= 0 || height <= 0) {
        Notification::create("Unsupported or corrupted GIF/Image!", NotificationIcon::Error)->show();
        return;
    }

    int outW = width;
    int outH = height;

    if (!settings.fullNativeRes) {
        int maxAllowedW = settings.unlockLimits ? 512 : 64;
        outW = std::clamp(settings.targetWidth, 8, maxAllowedW);
        outH = std::max(1, static_cast<int>(std::round(static_cast<float>(height) * (static_cast<float>(outW) / width))));
    }

    int framesToBuild = settings.unlockLimits ? frames : std::min(frames, std::clamp(settings.maxFrames, 1, 40));
    float startX = 360.0f;
    float startY = 165.0f;
    float spacing = 30.0f * settings.pixelScale;
    size_t frameStride = static_cast<size_t>(width) * height * 4;
    int totalObjectsPlaced = 0;

    for (int f = 0; f < framesToBuild; ++f) {
        int frameGroup = settings.startGroup + f;
        const unsigned char* framePtr = data + (f * frameStride);

        for (int y = 0; y < outH; ++y) {
            int srcY = settings.fullNativeRes ? y : std::min(height - 1, static_cast<int>((static_cast<float>(y) / outH) * height));
            for (int x = 0; x < outW; ++x) {
                int srcX = settings.fullNativeRes ? x : std::min(width - 1, static_cast<int>((static_cast<float>(x) / outW) * width));
                size_t idx = (static_cast<size_t>(srcY) * width + srcX) * 4;

                unsigned char r = framePtr[idx + 0];
                unsigned char g = framePtr[idx + 1];
                unsigned char b = framePtr[idx + 2];
                unsigned char a = framePtr[idx + 3];
                if (a < 100) continue;

                float posX = startX + (x * spacing);
                float posY = startY + ((outH - 1 - y) * spacing);

                if (auto* pixelObj = editor->createObject(917, { posX, posY }, false)) {
                    pixelObj->setScale(settings.pixelScale);
                    pixelObj->m_zLayer = ZLayer::B2;
                    pixelObj->setColor({ r, g, b });
                    if (framesToBuild > 1) pixelObj->addToGroup(frameGroup);
                    ++totalObjectsPlaced;
                }
            }
        }

        if (framesToBuild > 1 && f > 0) {
            float triggerX = 300.0f + ((f * settings.frameDelay) * 311.58f);
            if (auto* initHide = static_cast<EffectGameObject*>(editor->createObject(1049, { 150.0f, 300.0f + (f * 15.0f) }, false))) {
                initHide->m_targetGroupID = frameGroup;
                initHide->m_activateGroup = false;
            }
            if (auto* showTrig = static_cast<EffectGameObject*>(editor->createObject(1049, { triggerX, 360.0f }, false))) {
                showTrig->m_targetGroupID = frameGroup;
                showTrig->m_activateGroup = true;
            }
            if (auto* hidePrev = static_cast<EffectGameObject*>(editor->createObject(1049, { triggerX, 390.0f }, false))) {
                hidePrev->m_targetGroupID = frameGroup - 1;
                hidePrev->m_activateGroup = false;
            }
        }
    }

    if (delays) stbi_image_free(delays);
    stbi_image_free(data);
    editor->updateOptions();

    std::string msg = fmt::format("Imported {}x{} ({} frames, {} objs)!", outW, outH, framesToBuild, totalObjectsPlaced);
    Notification::create(msg, NotificationIcon::Success)->show();
}

class GifImportPopup : public geode::Popup<> {
protected:
    TextInput* m_widthInput = nullptr;
    TextInput* m_framesInput = nullptr;
    TextInput* m_fpsInput = nullptr;
    CCMenuItemToggler* m_unlockToggle = nullptr;
    CCMenuItemToggler* m_fullResToggle = nullptr;

    bool setup() override {
        this->setTitle("GIF & Image Importer");
        auto winSize = m_mainLayer->getContentSize();

        auto wLabel = CCLabelBMFont::create("Target Width (px):", "bigFont.fnt");
        wLabel->setScale(0.34f);
        wLabel->setPosition({ winSize.width / 2.0f - 75.0f, winSize.height - 52.0f });
        m_mainLayer->addChild(wLabel);

        m_widthInput = TextInput::create(90.0f, "32");
        m_widthInput->setString("32");
        m_widthInput->setCommonFilter(CommonFilter::Uint);
        m_widthInput->setPosition({ winSize.width / 2.0f + 75.0f, winSize.height - 52.0f });
        m_mainLayer->addChild(m_widthInput);

        auto fLabel = CCLabelBMFont::create("Max Frames:", "bigFont.fnt");
        fLabel->setScale(0.34f);
        fLabel->setPosition({ winSize.width / 2.0f - 75.0f, winSize.height - 86.0f });
        m_mainLayer->addChild(fLabel);

        m_framesInput = TextInput::create(90.0f, "20");
        m_framesInput->setString("20");
        m_framesInput->setCommonFilter(CommonFilter::Uint);
        m_framesInput->setPosition({ winSize.width / 2.0f + 75.0f, winSize.height - 86.0f });
        m_mainLayer->addChild(m_framesInput);

        auto fpsLabel = CCLabelBMFont::create("FPS Speed:", "bigFont.fnt");
        fpsLabel->setScale(0.34f);
        fpsLabel->setPosition({ winSize.width / 2.0f - 75.0f, winSize.height - 120.0f });
        m_mainLayer->addChild(fpsLabel);

        m_fpsInput = TextInput::create(90.0f, "12");
        m_fpsInput->setString("12");
        m_fpsInput->setCommonFilter(CommonFilter::Uint);
        m_fpsInput->setPosition({ winSize.width / 2.0f + 75.0f, winSize.height - 120.0f });
        m_mainLayer->addChild(m_fpsInput);

        auto menu = CCMenu::create();
        menu->setPosition({ winSize.width / 2.0f, winSize.height / 2.0f });
        m_mainLayer->addChild(menu);

        m_unlockToggle = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.65f);
        m_unlockToggle->setPosition({ -130.0f, -32.0f });
        menu->addChild(m_unlockToggle);

        auto unlockLabel = CCLabelBMFont::create("Unlock Limits (PC)", "bigFont.fnt");
        unlockLabel->setScale(0.28f);
        unlockLabel->setAnchorPoint({ 0.0f, 0.5f });
        unlockLabel->setPosition({ winSize.width / 2.0f - 112.0f, winSize.height / 2.0f - 32.0f });
        m_mainLayer->addChild(unlockLabel);

        m_fullResToggle = CCMenuItemToggler::createWithStandardSprites(this, nullptr, 0.65f);
        m_fullResToggle->setPosition({ 25.0f, -32.0f });
        menu->addChild(m_fullResToggle);

        auto fullResLabel = CCLabelBMFont::create("Full Res (No Scale)", "bigFont.fnt");
        fullResLabel->setScale(0.28f);
        fullResLabel->setAnchorPoint({ 0.0f, 0.5f });
        fullResLabel->setPosition({ winSize.width / 2.0f + 43.0f, winSize.height / 2.0f - 32.0f });
        m_mainLayer->addChild(fullResLabel);

        auto pickSpr = ButtonSprite::create("Pick GIF / Image", "goldFont.fnt", "GJ_button_01.png", 0.75f);
        auto pickBtn = CCMenuItemSpriteExtra::create(pickSpr, this, menu_selector(GifImportPopup::onPickFile));
        pickBtn->setPosition({ 0.0f, -82.0f });
        menu->addChild(pickBtn);

        return true;
    }

    void onPickFile(CCObject*) {
        GifImportSettings settings;
        int w = std::atoi(m_widthInput->getString().c_str());
        int f = std::atoi(m_framesInput->getString().c_str());
        int fps = std::atoi(m_fpsInput->getString().c_str());

        settings.unlockLimits = m_unlockToggle && m_unlockToggle->isToggled();
        settings.fullNativeRes = m_fullResToggle && m_fullResToggle->isToggled();

        if (settings.unlockLimits) {
            settings.targetWidth = (w >= 4) ? w : 64;
            settings.maxFrames = (f >= 1) ? f : 100;
        } else {
            settings.targetWidth = (w >= 8 && w <= 64) ? w : 32;
            settings.maxFrames = (f >= 1 && f <= 40) ? f : 20;
        }

        int validFps = (fps >= 1 && fps <= 60) ? fps : 12;
        settings.frameDelay = 1.0f / static_cast<float>(validFps);

        utils::file::FilePickOptions options;
        options.filters = { { "GIF & Images", { "*.gif", "*.png", "*.jpg", "*.jpeg" } } };
        this->onClose(nullptr);

        utils::file::pick(utils::file::PickMode::OpenFile, options).listen([settings](auto result) {
            if (!result.isOk()) {
                Notification::create("File selection canceled.", NotificationIcon::Warning)->show();
                return;
            }
            auto path = result.unwrap();
            if (auto* editor = LevelEditorLayer::get()) {
                importGifToEditor(editor, path, settings);
