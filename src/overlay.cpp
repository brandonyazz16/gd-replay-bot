#include "bot.hpp"

#include <Geode/modify/PauseLayer.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>
#include <numeric>

using namespace geode::prelude;

// The overlay: tabs on the left, options on the right. The level freezes while it's open.

namespace {
    constexpr float WIDTH = 430, HEIGHT = 270, SIDE = 105;
    constexpr float LEFT = SIDE + 16, RIGHT = WIDTH - 16, ROW = 26;
    constexpr ccColor3B GRAY { 140, 140, 140 };
    constexpr std::array TABS { "Record", "Assist", "Updater", "Render", "Keybinds" };

    // An on/off switch.
    class Switch : public CCNode {
        CCDrawNode* m_art = nullptr;

    public:
        static Switch* create(bool on) {
            auto node = new Switch();
            node->init();
            node->autorelease();
            node->setContentSize({ 26, 14 });
            node->m_art = CCDrawNode::create();
            node->addChild(node->m_art);
            node->set(on);
            return node;
        }

        void set(bool on) {
            float back = on ? .85f : .3f, knob = on ? .1f : .6f;
            m_art->clear();
            m_art->drawSegment({ 7, 7 }, { 19, 7 }, 7, { back, back, back, 1 });
            m_art->drawDot({ on ? 19.f : 7.f, 7 }, 5, { knob, knob, knob, 1 });
        }
    };
}

class Overlay : public Popup {
    std::array<std::vector<CCNode*>, TABS.size()> m_pages;
    std::array<CCLabelBMFont*, TABS.size()> m_tabLabels {};
    CCDrawNode* m_mark = nullptr;
    TextInput* m_name = nullptr;
    CCLabelBMFont* m_status = nullptr;
    CCLabelBMFont* m_accuracy = nullptr;
    std::vector<std::string> m_files;
    size_t m_file = 0;
    size_t m_building = 0; // the tab being filled
    size_t m_shown = 0;
    float m_y = 0;         // where the next row goes

    // ---------- pieces ----------

    void add(CCNode* node, CCPoint at, CCNode* parent) {
        node->setPosition(at);
        parent->addChild(node);
        m_pages[m_building].push_back(node);
    }

    CCLabelBMFont* text(char const* words, CCPoint at, ccColor3B color = ccWHITE) {
        auto label = CCLabelBMFont::create(words, "chatFont.fnt");
        label->setAnchorPoint({ 0, .5f });
        label->setScale(.75f);
        label->setColor(color);
        add(label, at, m_mainLayer);
        return label;
    }

    CCMenuItemSpriteExtra* button(char const* words, CCPoint at, auto action) {
        auto label = CCLabelBMFont::create(words, "bigFont.fnt");
        label->setScale(.38f);
        auto item = CCMenuItemExt::createSpriteExtra(label, [action](auto) { action(); });
        add(item, at, m_buttonMenu);
        return item;
    }

    void beginTab(size_t tab) {
        m_building = tab;
        m_y = HEIGHT - 30;
    }

    float nextRow() {
        auto y = m_y;
        m_y -= ROW;
        return y;
    }

    void toggle(char const* name, bool on, std::function<void(bool)> change) {
        auto y = nextRow();
        text(name, { LEFT, y });
        auto art = Switch::create(on);
        auto item = CCMenuItemExt::createSpriteExtra(art, [art, change, now = on](auto) mutable {
            now = !now;
            art->set(now);
            change(now);
        });
        add(item, { RIGHT - 13, y }, m_buttonMenu);
    }

    void toggle(char const* name, char const* setting) {
        toggle(name, Mod::get()->getSettingValue<bool>(setting), [setting](bool on) {
            Mod::get()->setSettingValue<bool>(setting, on);
        });
    }

    TextInput* box(char const* name, std::string const& value, float width) {
        auto y = nextRow();
        text(name, { LEFT, y });
        auto input = TextInput::create(CCSize { width, 20 }, "", "chatFont.fnt");
        input->setString(value);
        add(input, { RIGHT - width / 2, y }, m_mainLayer);
        return input;
    }

    template <class T>
    void number(char const* name, char const* setting, T low, T high) {
        auto value = Mod::get()->getSettingValue<T>(setting);
        auto input = box(name, fmt::format("{:g}", static_cast<double>(value)), 80);
        input->setCommonFilter(std::is_same_v<T, double> ? CommonFilter::Float : CommonFilter::Uint);
        input->setCallback([=](std::string const& typed) {
            if (auto n = numFromString<T>(typed)) {
                Mod::get()->setSettingValue<T>(setting, std::clamp(n.unwrap(), low, high));
            }
        });
    }

    void words(char const* name, char const* setting) {
        auto input = box(name, Mod::get()->getSettingValue<std::string>(setting), 180);
        input->setCommonFilter(CommonFilter::Any);
        input->setCallback([=](std::string const& typed) {
            Mod::get()->setSettingValue<std::string>(setting, typed);
        });
    }

    // ---------- tabs ----------

    void buildRecord() {
        beginTab(0);
        m_status = text("", { LEFT, nextRow() }, GRAY);
        m_accuracy = text("", { LEFT, nextRow() }, GRAY);
        auto y = nextRow();
        button("Record", { LEFT + 35, y }, [this] { onClose(nullptr); actions::start(Record); });
        button("Play", { LEFT + 145, y }, [this] { onClose(nullptr); actions::start(Play); });
        button("Stop", { LEFT + 245, y }, [this] { actions::stop(); refresh(); });
        button("Record From Here", { (LEFT + RIGHT) / 2, nextRow() }, [this] { onClose(nullptr); actions::recordFromHere(); });

        y = nextRow();
        m_name = TextInput::create(CCSize { 210, 22 }, "Macro name", "chatFont.fnt");
        m_name->setCommonFilter(CommonFilter::Any);
        add(m_name, { (LEFT + RIGHT) / 2, y }, m_mainLayer);
        button("<", { LEFT + 15, y }, [this] { browse(-1); });
        button(">", { RIGHT - 15, y }, [this] { browse(1); });

        y = nextRow();
        button("Save", { LEFT + 35, y }, [this] {
            std::string name = m_name->getString();
            // A name, not a path.
            std::erase_if(name, [](char c) { return std::string_view("\\/:*?\"<>|").contains(c); });
            if (name.ends_with(".gdr")) name.resize(name.size() - 4);
            actions::save(name.empty() ? "macro" : name);
        });
        button("Load", { LEFT + 145, y }, [this] {
            if (m_files.empty()) browse(0);
            else actions::load(m_files[m_file]);
            refresh();
        });
        button("Folder", { LEFT + 245, y }, [] { file::openFolder(Mod::get()->getConfigDir()); });
        nextRow();
        toggle("Block Inputs During Playback", "block-inputs");
        toggle("Practice Fix", "practice-fix");
    }

    void buildAssist() {
        beginTab(1);
        toggle("Speedhack", g.speedOn, [](bool on) { g.speedOn = on; g.updateAudio(); });
        number<double>("Speed", "speed", .01, 10);
        toggle("Audio Speedhack", "audio-speed");
        toggle("Frame Stepper", g.stepper, [](bool on) { g.stepper = on && PlayLayer::get(); g.updateAudio(); });
        toggle("Trajectory", "trajectory");
        number<int64_t>("Trajectory Length", "trajectory-steps", 10, 2000);
        toggle("Hitboxes", "hitboxes");
        toggle("Hitbox Trail", "hitbox-trail");
        number<int64_t>("Hitbox Trail Length", "hitbox-trail-length", 1, 5000);
    }

    void buildUpdater() {
        beginTab(2);
        toggle("FPS Bypass", "fps-bypass");
        number<double>("FPS", "fps", 1, 10000);
        number<double>("TPS", "tps", 240, 10000);
        toggle("Lock Delta", "lock-delta");
        toggle("Real Time", "real-time");
        toggle("Dynamic UPR", "dynamic-upr");
        number<int64_t>("Target FPS", "target-fps", 1, 10000);
    }

    void buildRender() {
        beginTab(3);
        auto y = nextRow();
        text("Codec (NVENC)", { LEFT, y });
        auto label = CCLabelBMFont::create(Mod::get()->getSettingValue<std::string>("render-codec").c_str(), "bigFont.fnt");
        label->setScale(.38f);
        add(CCMenuItemExt::createSpriteExtra(label, [label](CCMenuItemSpriteExtra* item) {
            auto now = Mod::get()->getSettingValue<std::string>("render-codec");
            std::string next = now == "H.264" ? "HEVC" : now == "HEVC" ? "AV1" : "H.264";
            Mod::get()->setSettingValue<std::string>("render-codec", next);
            label->setString(next.c_str());
            item->updateSprite();
        }), { RIGHT - 30, y }, m_buttonMenu);
        number<int64_t>("Quality (lower is better)", "render-quality", 1, 51);
        number<int64_t>("Height", "render-height", 144, 4320);
        number<int64_t>("Video FPS", "render-fps", 1, 480);
        words("ffmpeg", "ffmpeg");
        words("Extra Options", "render-extra");
        nextRow();
        y = nextRow();
        button("Render", { LEFT + 40, y }, [this] { onClose(nullptr); render::start(); });
        button("Folder", { LEFT + 245, y }, [] { file::openFolder(actions::renders()); });
    }

    void buildKeybinds() {
        beginTab(4);
        for (auto key : { "key-overlay", "key-stepper", "key-step", "key-speed", "key-trajectory", "key-hitboxes" }) {
            auto setting = std::static_pointer_cast<KeybindSettingV3>(Mod::get()->getSetting(key));
            if (!setting) continue;
            std::string binds;
            for (auto const& bind : setting->getValue()) {
                if (!binds.empty()) binds += ", ";
                binds += bind.toString();
            }
            auto y = nextRow();
            text(setting->getDisplayName().c_str(), { LEFT, y });
            auto label = text(binds.empty() ? "none" : binds.c_str(), { RIGHT, y }, GRAY);
            label->setAnchorPoint({ 1, .5f });
        }
        nextRow();
        button("Change", { LEFT + 40, nextRow() }, [] { openSettingsPopup(Mod::get(), false); });
    }

    // ---------- doing things ----------

    void refresh() {
        auto drift = brain_drift(g.brain);
        m_accuracy->setString(
            !drift.checked ? "Accuracy: record, then play it back to find out" :
            !drift.step ? fmt::format("Accuracy: exact for all {} steps checked", drift.checked).c_str() :
            fmt::format("Accuracy: first drift at step {} ({:.2f}s)", drift.step, drift.step / g.currentTps()).c_str()
        );
        char const* modes[] { "Off", "Recording", "Playing" };
        m_status->setString(fmt::format(
            "{}, {} inputs, {:g} TPS",
            render::active() ? "Rendering" : modes[g.mode()], brain_macro_inputs(g.brain), g.currentTps()
        ).c_str());
    }

    // Shows the next macro in the folder.
    void browse(int by) {
        m_files.clear();
        auto files = file::readDirectory(actions::macros());
        if (!files) return;
        for (auto const& file : files.unwrap()) {
            auto last = file.filename();
            if (!last) continue;
            auto name = last->string();
            if (name.ends_with(".gdr") || name.ends_with(".gdr.json") || name.ends_with(".gdr2")) m_files.push_back(name);
        }
        if (m_files.empty()) return;
        m_file = (m_file + m_files.size() + by) % m_files.size();
        m_name->setString(m_files[m_file]);
    }

    void show(size_t tab) {
        // Hidden pages are also moved far away, so nothing on them can be clicked.
        constexpr float AWAY = 10000;
        for (size_t t = 0; t < TABS.size(); ++t) {
            bool on = t == tab;
            for (auto node : m_pages[t]) {
                if (node->isVisible() == on) continue;
                node->setVisible(on);
                node->setPositionX(node->getPositionX() + (on ? -AWAY : AWAY));
            }
            m_tabLabels[t]->setColor(on ? ccWHITE : GRAY);
        }
        auto y = HEIGHT - 60 - tab * 30.f;
        m_mark->clear();
        m_mark->drawRect(CCRect { 8, y - 12, SIDE - 16, 24 }, { 1, 1, 1, .12f }, 0, { 0, 0, 0, 0 });
        m_shown = tab;
        s_lastTab = tab;
    }

    bool init() override {
        if (!Popup::init(WIDTH, HEIGHT, "square02b_001.png")) return false;
        m_noElasticity = true;
        m_bgSprite->setColor({ 18, 18, 18 });
        m_closeBtn->setVisible(false);
        m_closeBtn->setPositionX(-10000); // Left Alt or Escape closes it

        auto side = CCDrawNode::create();
        side->drawSegment({ SIDE, 10 }, { SIDE, HEIGHT - 10 }, .5f, { 1, 1, 1, .15f });
        m_mainLayer->addChild(side);
        m_mark = CCDrawNode::create();
        m_mainLayer->addChild(m_mark);
        auto title = CCLabelBMFont::create("Replay Bot", "bigFont.fnt");
        title->setScale(.38f);
        title->setPosition({ SIDE / 2, HEIGHT - 25 });
        m_mainLayer->addChild(title);

        for (size_t t = 0; t < TABS.size(); ++t) {
            auto label = CCLabelBMFont::create(TABS[t], "bigFont.fnt");
            label->setScale(.36f);
            auto item = CCMenuItemExt::createSpriteExtra(label, [this, t](auto) { show(t); });
            item->setPosition({ SIDE / 2, HEIGHT - 60 - t * 30.f });
            m_buttonMenu->addChild(item);
            m_tabLabels[t] = label;
        }
        buildRecord();
        buildAssist();
        buildUpdater();
        buildRender();
        buildKeybinds();
        refresh();
        show(s_lastTab);
        return true;
    }

    void onClose(CCObject* sender) override {
        s_open = nullptr;
        g.menuOpen = false;
        g.updateAudio();
        auto layer = PlayLayer::get();
        if (layer && !layer->m_isPaused && !layer->m_hasCompletedLevel) PlatformToolbox::hideCursor();
        Popup::onClose(sender);
    }

    void onExit() override {
        // The scene changed underneath it.
        if (s_open == this) {
            s_open = nullptr;
            g.menuOpen = false;
        }
        Popup::onExit();
    }

    static inline Overlay* s_open = nullptr;
    static inline size_t s_lastTab = 0;

public:
    static void toggleOpen() {
        if (s_open) return s_open->onClose(nullptr);
        auto overlay = new Overlay();
        if (!overlay->init()) {
            delete overlay;
            return;
        }
        overlay->autorelease();
        s_open = overlay;
        g.menuOpen = true;
        g.updateAudio();
        PlatformToolbox::showCursor();
        overlay->FLAlertLayer::show();
    }
};

void toggleOverlay() { Overlay::toggleOpen(); }

class $modify(PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        auto menu = this->getChildByID("right-button-menu");
        if (!menu) return;
        auto sprite = ButtonSprite::create("Bot", "bigFont.fnt", "GJ_button_05.png", .8f);
        sprite->setScale(.6f);
        menu->addChild(CCMenuItemExt::createSpriteExtra(sprite, [](auto) { toggleOverlay(); }));
        menu->updateLayout();
    }
};
