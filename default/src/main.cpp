#include <Geode/Geode.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/SliderNode.hpp>
#include <Geode/ui/TextInput.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

using namespace geode::prelude;

struct JigglePart {
    CCDrawNode* node;
    CCPoint restPos;
    CCPoint velocity = {0.f, 0.f};
    bool enabled = false;
    float stiffness = 120.f;
    float damping = 6.f;
};

struct BodySettings {
    bool jiggleHead = false;
    bool jiggleChest = true;
    bool jiggleStomach = false;
    bool jiggleHips = true;
    bool jiggleArms = false;
    bool jiggleLegs = false;
    float bounciness = 0.65f;
    float scale = 1.0f;
};

class OutlineCharacter : public CCNode {
protected:
    std::vector<JigglePart> m_parts;
    CCPoint m_lastWorldPos;

    static std::string toLower(std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
            return std::tolower(c);
        });
        return s;
    }

    static bool hasWord(std::string const& text, std::vector<std::string> const& keywords) {
        for (auto const& kw : keywords) {
            if (text.find(kw) != std::string::npos) return true;
        }
        return false;
    }

    void drawOvalOutline(CCDrawNode* draw, float width, float height, float thickness = 1.8f) {
        const int segments = 20;
        std::vector<CCPoint> verts;
        float rx = width * 0.5f;
        float ry = height * 0.5f;

        for (int i = 0; i < segments; ++i) {
            float angle = (2.f * 3.14159265f * i) / segments;
            verts.push_back({std::cos(angle) * rx, std::sin(angle) * ry});
        }

        draw->drawPolygon(
            verts.data(),
            verts.size(),
            {0.f, 0.f, 0.f, 0.f},
            thickness,
            {1.f, 1.f, 1.f, 1.f}
        );
    }

    void drawTriangleOutline(CCDrawNode* draw, float width, float height, float thickness = 1.8f) {
        CCPoint verts[3] = {
            {-width * 0.5f, -height * 0.5f},
            {width * 0.5f, -height * 0.5f},
            {0.f, height * 0.5f}
        };
        draw->drawPolygon(verts, 3, {0.f, 0.f, 0.f, 0.f}, thickness, {1.f, 1.f, 1.f, 1.f});
    }

public:
    static OutlineCharacter* create(std::string const& prompt, BodySettings const& settings) {
        auto ret = new OutlineCharacter();
        if (ret && ret->init(prompt, settings)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    bool init(std::string const& prompt, BodySettings const& settings) {
        if (!CCNode::init()) return false;

        this->setScale(settings.scale);

        float stiffness = 220.f - (settings.bounciness * 155.f);
        float damping = 12.f - (settings.bounciness * 8.8f);

        std::string p = toLower(prompt);

        // Built-in character presets
        if (hasWord(p, {"miku", "hatsune"})) {
            p += " slim twintails hair";
        } else if (hasWord(p, {"goku", "vegeta", "saiyan"})) {
            p += " muscular spiky hair";
        } else if (hasWord(p, {"sonic"})) {
            p += " short big head spiky tail";
        } else if (hasWord(p, {"neko", "catgirl", "cat"})) {
            p += " curvy cat ears tail";
        } else if (hasWord(p, {"bunny", "rabbit"})) {
            p += " curvy bunny ears tail";
        }

        // Body archetype modifiers
        bool curvy = hasWord(p, {"curvy", "thick", "thicc", "hourglass", "woman", "girl", "female"});
        bool muscular = hasWord(p, {"muscular", "buff", "strong", "heavy", "tank", "guy", "man"});
        bool slim = hasWord(p, {"slim", "skinny", "thin", "petite"});
        bool chubby = hasWord(p, {"chubby", "fat", "wide", "round"});
        bool tall = hasWord(p, {"tall", "giant", "long"});
        bool shortBody = hasWord(p, {"short", "small", "tiny", "chibi"});

        float headSize = hasWord(p, {"big head", "chibi"}) ? 30.f : (hasWord(p, {"small head"}) ? 17.f : 22.f);

        float chestW = muscular ? 36.f : (chubby ? 34.f : (curvy ? 29.f : (slim ? 20.f : 25.f)));
        float chestH = curvy ? 21.f : (chubby ? 22.f : 18.f);

        // Bust / chest size modifiers
        float bustSize = curvy ? 13.f : (slim ? 7.f : 9.f);
        bool hasBust = !muscular && !hasWord(p, {"flat", "no chest", "male", "man", "guy"});
        if (hasWord(p, {"big chest", "huge chest", "big boobs", "busty", "large chest"})) {
            bustSize = 17.f;
            hasBust = true;
        } else if (hasWord(p, {"medium chest", "chest", "boobs"})) {
            bustSize = 13.f;
            hasBust = true;
        } else if (hasWord(p, {"small chest"})) {
            bustSize = 8.f;
            hasBust = true;
        }

        // Stomach / waist modifiers
        float stomachW = chubby ? 36.f : (muscular ? 27.f : (curvy ? 19.f : (slim ? 16.f : 22.f)));
        float stomachH = tall ? 23.f : (shortBody ? 13.f : 17.f);
        if (hasWord(p, {"big stomach", "belly", "pregnant", "gut"})) {
            stomachW = 38.f;
            stomachH = 24.f;
        } else if (hasWord(p, {"thin waist", "small waist", "snatched"})) {
            stomachW = 15.f;
        }

        // Hips modifiers
        float hipsW = curvy ? 35.f : (chubby ? 36.f : (muscular ? 27.f : (slim ? 19.f : 24.f)));
        float hipsH = curvy ? 18.f : 14.f;
        if (hasWord(p, {"wide hips", "big hips"})) {
            hipsW = 40.f;
            hipsH = 20.f;
        }

        // Arms & Legs modifiers
        float armW = muscular ? 12.f : (chubby ? 11.f : (slim ? 6.f : 8.f));
        float armH = tall ? 40.f : (shortBody ? 24.f : 32.f);
        if (hasWord(p, {"long arms"})) armH = 44.f;

        float legW = curvy ? 12.5f : (muscular ? 13.f : (chubby ? 13.f : (slim ? 7.f : 9.f)));
        float legH = tall ? 48.f : (shortBody ? 26.f : 36.f);
        if (hasWord(p, {"thick thighs", "big legs"})) legW = 15.f;
        if (hasWord(p, {"long legs"})) legH = 52.f;

        // Vertical stacking coordinates
        float legY = legH * 0.5f;
        float hipsY = legH + hipsH * 0.45f;
        float stomachY = hipsY + hipsH * 0.45f + stomachH * 0.45f;
        float chestY = stomachY + stomachH * 0.45f + chestH * 0.45f;
        float headY = chestY + chestH * 0.5f + headSize * 0.55f;

        // 1. Legs
        addOvalPart("LeftLeg", {-hipsW * 0.26f, legY}, legW, legH, settings.jiggleLegs, stiffness, damping);
        addOvalPart("RightLeg", {hipsW * 0.26f, legY}, legW, legH, settings.jiggleLegs, stiffness, damping);

        // 2. Hips
        addOvalPart("Hips", {0.f, hipsY}, hipsW, hipsH, settings.jiggleHips, stiffness, damping);

        // 3. Stomach
        addOvalPart("Stomach", {0.f, stomachY}, stomachW, stomachH, settings.jiggleStomach, stiffness, damping);

        // 4. Chest & Bust
        addOvalPart("UpperChest", {0.f, chestY}, chestW, chestH, settings.jiggleChest, stiffness, damping);
        if (hasBust) {
            addOvalPart("LeftBust", {-chestW * 0.23f, chestY - 1.f}, bustSize, bustSize, settings.jiggleChest, stiffness, damping);
            addOvalPart("RightBust", {chestW * 0.23f, chestY - 1.f}, bustSize, bustSize, settings.jiggleChest, stiffness, damping);
        }

        // 5. Arms
        float armX = chestW * 0.5f + armW * 0.55f;
        float armY = chestY + chestH * 0.3f - armH * 0.45f;
        addOvalPart("LeftArm", {-armX, armY}, armW, armH, settings.jiggleArms, stiffness, damping);
        addOvalPart("RightArm", {armX, armY}, armW, armH, settings.jiggleArms, stiffness, damping);

        // 6. Head
        addOvalPart("Head", {0.f, headY}, headSize, headSize, settings.jiggleHead, stiffness, damping);

        // 7. Hair & Accessories
        if (hasWord(p, {"twintails", "pigtails"})) {
            addOvalPart("LeftTwintail", {-headSize * 0.75f, headY - 8.f}, 9.f, 34.f, true, stiffness, damping);
            addOvalPart("RightTwintail", {headSize * 0.75f, headY - 8.f}, 9.f, 34.f, true, stiffness, damping);
        } else if (hasWord(p, {"ponytail"})) {
            addOvalPart("Ponytail", {-headSize * 0.65f, headY - 4.f}, 10.f, 28.f, true, stiffness, damping);
        } else if (hasWord(p, {"long hair", "hair"})) {
            addOvalPart("HairBack", {0.f, headY - 6.f}, headSize * 1.25f, 32.f, settings.jiggleHead, stiffness, damping);
        }

        if (hasWord(p, {"spiky"})) {
            addTrianglePart("SpikeTop", {0.f, headY + headSize * 0.65f}, 14.f, 14.f, settings.jiggleHead, stiffness, damping);
            addTrianglePart("SpikeLeft", {-headSize * 0.55f, headY + headSize * 0.35f}, 12.f, 12.f, settings.jiggleHead, stiffness, damping);
            addTrianglePart("SpikeRight", {headSize * 0.55f, headY + headSize * 0.35f}, 12.f, 12.f, settings.jiggleHead, stiffness, damping);
        }

        if (hasWord(p, {"cat ears", "ears"})) {
            float earY = headY + headSize * 0.55f;
            addTrianglePart("LeftEar", {-headSize * 0.32f, earY}, 9.f, 11.f, settings.jiggleHead, stiffness, damping);
            addTrianglePart("RightEar", {headSize * 0.32f, earY}, 9.f, 11.f, settings.jiggleHead, stiffness, damping);
        } else if (hasWord(p, {"bunny ears"})) {
            float earY = headY + headSize * 0.75f;
            addOvalPart("LeftBunnyEar", {-headSize * 0.25f, earY}, 6.f, 20.f, true, stiffness, damping);
            addOvalPart("RightBunnyEar", {headSize * 0.25f, earY}, 6.f, 20.f, true, stiffness, damping);
        }

        if (hasWord(p, {"tail"})) {
            addOvalPart("Tail", {-hipsW * 0.65f, hipsY + 4.f}, 24.f, 7.f, true, stiffness, damping);
        }

        if (hasWord(p, {"wings", "angel", "demon"})) {
            addOvalPart("LeftWing", {-chestW * 0.9f, chestY + 6.f}, 22.f, 12.f, true, stiffness, damping);
            addOvalPart("RightWing", {chestW * 0.9f, chestY + 6.f}, 22.f, 12.f, true, stiffness, damping);
        }

        m_lastWorldPos = this->getPosition();
