#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/utils/file.hpp>
#include <Geode/utils/base64.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <vector>

using namespace geode::prelude;

static constexpr const char* DATA_PREFIX = "GDMEDIA_V1|";

struct EmbeddedMediaData {
    bool valid = false;
    float mediaX = 300.f;
    float mediaY = 150.f;
    float mediaScale = 1.0f;
    bool hasTrigger = false;
    float trigX = 150.f;
    float trigY = 90.f;
    std::string base64Data;

    std::string serialize() const {
        return fmt::format(
            "{}{:.2f}|{:.2f}|{:.4f}|{}|{:.2f}|{:.2f}|{}",
            DATA_PREFIX,
            mediaX, mediaY, mediaScale,
            hasTrigger ? 1 : 0,
            trigX, trigY,
            base64Data
        );
    }

    static EmbeddedMediaData deserialize(std::string const& raw) {
        EmbeddedMediaData out;
        if (!raw.starts_with(DATA_PREFIX)) return out;

        std::string body = raw.substr(std::strlen(DATA_PREFIX));
        std::vector<std::string> parts;
        size_t start = 0;
        for (int i = 0; i < 6; ++i) {
            size_t pos = body.find('|', start);
            if (pos == std::string::npos) return out;
            parts.push_back(body.substr(start, pos - start));
            start = pos + 1;
        }
        parts.push_back(body.substr(start));

        try {
            out.mediaX = std::stof(parts[0]);
            out.mediaY = std::stof(parts[1]);
            out.mediaScale = std::stof(parts[2]);
            out.hasTrigger = (std::stoi(parts[3]) == 1);
            out.trigX = std::stof(parts[4]);
            out.trigY = std::stof(parts[5]);
            out.base64Data = parts[6];
            out.valid = true;
        } catch (...) {
            out.valid = false;
        }
        return out;
    }
};

CCNode* createNodeFromBase64(std::string const& b64, std::string const& cacheKey) {
    CCSprite* sprite = nullptr;

    if (!b64.empty()) {
        auto decoded = base64::decode(b64);
        if (decoded.isOk()) {
            auto bytes = decoded.unwrap();
            auto tempDir = Mod::get()->getSaveDir() / "level_cache";
            std::error_code ec;
            std::filesystem::create_directories(tempDir, ec);

            auto tempFile = tempDir / fmt::format("{}.bin", cacheKey);
            std::ofstream out(tempFile, std::ios::binary);
            if (out.is_open()) {
                out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                out.close();

                std::string pathStr = tempFile.string();
                CCTextureCache::sharedTextureCache()->removeTextureForKey(pathStr.c_str());
                sprite = CCSprite::create(pathStr.c_str());
            }
        }
    }

    if (!sprite) {
        sprite = CCSprite::create("GJ_button_01.png");
        if (!sprite) sprite = CCSprite::create();
    }

    sprite->setID("embedded-media-node"_spr);
    return sprite;
}

TextGameObject* findDataObject(GJBaseGameLayer* layer) {
    if (!layer || !layer->m_objects) return nullptr;
    for (auto* obj : CCArrayExt<GameObject*>(layer->m_objects)) {
        if (obj && obj->m_objectID == 914) {
            if (auto* textObj = typeinfo_cast<TextGameObject*>(obj)) {
                if (std::string(textObj->m_text).starts_with(DATA_PREFIX)) {
                    return textObj;
                }
            }
        }
    }
    return nullptr;
}

class $modify(MediaEditorUI, EditorUI) {
    struct Fields {
        bool m_editingMedia = false;
        bool m_fillMode = false;
        bool m_dragging = false;
        bool m_wasPinching = false;
        CCNode* m_mediaNode = nullptr;
        CCDrawNode* m_linkLine = nullptr;
        ButtonSprite* m_editBtnSprite = nullptr;
        EmbeddedMediaData m_data;
        CCPoint m_lastTouchWorld = CCPointZero;
        float m_initialPinchDist = 0.f;
        float m_initialPinchScale = 1.f;
    };

    bool init(LevelEditorLayer* editorLayer) {
        if (!EditorUI::init(editorLayer)) return false;

        if (auto* existingObj = findDataObject(editorLayer)) {
            m_fields->m_data = EmbeddedMediaData::deserialize(existingObj->m_text);
        }

        auto media = createNodeFromBase64(m_fields->m_data.base64Data, "editor_preview");
        media->setPosition({ m_fields->m_data.mediaX, m_fields->m_data.mediaY });
        media->setScale(m_fields->m_data.mediaScale);
        media->setZOrder(-5);
        editorLayer->m_objectLayer->addChild(media);
        m_fields->m_mediaNode = media;

        auto line = CCDrawNode::create();
        line->setZOrder(10);
        editorLayer->m_objectLayer->addChild(line);
        m_fields->m_linkLine = line;
        this->redrawTriggerLink();

        auto winSize = CCDirector::sharedDirector()->getWinSize();
        auto menu = CCMenu::create();
        menu->setPosition({ 42.f, winSize.height / 2.f });
        menu->setID("media-editor-menu"_spr);

        auto addBtn = [&](const char* label, const char* bg, float yOffset, SEL_MenuHandler cb) -> ButtonSprite* {
            auto spr = ButtonSprite::create(label, "goldFont.fnt", bg, 0.45f);
            auto btn = CCMenuItemSpriteExtra::create(spr, this, cb);
            btn->setPosition({ 0.f, yOffset });
            menu->addChild(btn);
            return spr;
        };

        addBtn("Import",   "GJ_button_03.png",  82.f, menu_selector(MediaEditorUI::onImportMedia));
        m_fields->m_editBtnSprite = addBtn("Move: OFF", "GJ_button_04.png", 49.f, menu_selector(MediaEditorUI::onToggleEdit));
        addBtn("Size +",   "GJ_button_01.png",  16.f, menu_selector(MediaEditorUI::onMediaGrow));
        addBtn("Size -",   "GJ_button_01.png", -16.f, menu_selector(MediaEditorUI::onMediaShrink));
        addBtn("Fit Cam",  "GJ_button_02.png", -49.f, menu_selector(MediaEditorUI::onFitToCamera));
        addBtn("Trigger",  "GJ_button_05.png", -82.f, menu_selector(MediaEditorUI::onPlaceTriggerBlock));

        this->addChild(menu);
        return true;
    }

    void syncDataToLevel() {
        if (!m_editorLayer) return;
        m_fields->m_data.valid = true;

        auto* dataObj = findDataObject(m_editorLayer);
        if (!dataObj) {
            auto* obj = m_editorLayer->createObject(914, { -500.f, -500.f }, false);
            dataObj = typeinfo_cast<TextGameObject*>(obj);
            if (dataObj) {
                dataObj->setVisible(false);
                dataObj->setScale(0.01f);
            }
        }

        if (dataObj) {
            dataObj->updateTextObject(m_fields->m_data.serialize(), false);
        }
    }

    void redrawTriggerLink() {
        if (!m_fields->m_linkLine || !m_fields->m_mediaNode) return;
        m_fields->m_linkLine->clear();
        if (m_fields->m_data.hasTrigger) {
            m_fields->m_linkLine->drawSegment(
                { m_fields->m_data.trigX, m_fields->m_data.trigY },
                m_fields->m_mediaNode->getPosition(),
                1.5f,
                { 0.f, 1.f, 0.7f, 0.55f }
            );
        }
    }

    void reloadMediaNode() {
        if (!m_editorLayer || !m_editorLayer->m_objectLayer) return;
        if (m_fields->m_mediaNode) {
            m_fields->m_mediaNode->removeFromParent();
        }
        auto media = createNodeFromBase64(m_fields->m_data.base64Data, "editor_preview");
        media->setPosition({ m_fields->m_data.mediaX, m_fields->m_data.mediaY });
        media->setScale(m_fields->m_data.mediaScale);
        media->setZOrder(-5);
        m_editorLayer->m_objectLayer->addChild(media);
        m_fields->m_mediaNode = media;
        this->redrawTriggerLink();
    }

    void onImportMedia(CCObject*) {
        file::FilePickOptions options;
        options.filters = {
            { "GIFs & Images", { "*.gif", "*.png", "*.jpg", "*.jpeg" } }
        };

        async::spawn(
            file::pick(file::PickMode::OpenFile, options),
            [self = WeakRef(this)](Result<std::optional<std::filesystem::path>> res) {
                if (!res.isOk()) return;
                auto optPath = res.unwrap();
                if (!optPath.has_value()) return;

                auto pickedPath = optPath.value();
                std::ifstream file(pickedPath, std::ios::binary | std::ios::ate);
                if (!file.is_open()) return;

                std::streamsize size = file.tellg();
                if (size <= 0 || size > 120 * 1024) {
                    Notification::create("Keep file under 120 KB so level can upload!", NotificationIcon::Error)->show();
                    return;
                }

                file.seekg(0, std::ios::beg);
                std::vector<uint8_t> buffer(size);
                if (!file.read(reinterpret_cast<char*>(buffer.data()), size)) return;

                std::string encoded = base64::encode(buffer);

                if (auto ui = self.lock()) {
                    ui->m_fields->m_data.base64Data = encoded;
                    ui->reloadMediaNode();
                    ui->syncDataToLevel();
                    Notification::create("Embedded into level! Ready to upload.", NotificationIcon::Success)->show();
                }
            }
        );
    }

    void onToggleEdit(CCObject*) {
        m_fields->m_editingMedia = !m_fields->m_editingMedia;
        if (m_fields->m_editBtnSprite) {
            m_fields->m_editBtnSprite->setString(m_fields->m_editingMedia ? "Move: ON" : "Move: OFF");
        }
        Notification::create(
            m_fields->m_editingMedia ? "Move ON: Drag/Pinch moves image (Camera locked)" : "Move OFF: Normal editor camera",
            NotificationIcon::Info
        )->show();
    }

    void onMediaGrow(CCObject*) {
        if (!m_fields->m_mediaNode) return;
