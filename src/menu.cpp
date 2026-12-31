#include "bot.hpp"

#include <Geode/modify/PauseLayer.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>

using namespace geode::prelude;

// The menu: record, play, render, and pick a macro. Every option lives in Geode's own settings page.
class BotMenu : public Popup {
    TextInput* m_name = nullptr;
    CCLabelBMFont* m_status = nullptr;
    std::vector<std::string> m_files;
    size_t m_file = 0;

    void button(char const* text, CCPoint at, auto action) {
        auto sprite = ButtonSprite::create(text, "bigFont.fnt", "GJ_button_05.png", .8f);
        sprite->setScale(.6f);
        auto item = CCMenuItemExt::createSpriteExtra(sprite, [action](auto) { action(); });
        item->setPosition(at);
        m_buttonMenu->addChild(item);
    }

    void refresh() {
        char const* modes[] { "Off", "Recording", "Playing" };
        m_status->setString(fmt::format(
            "{} - {} inputs - {:g} TPS",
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

    bool init() override {
        if (!Popup::init(340, 200, "square02_small.png")) return false;
        this->setTitle("GD Replay Bot", "bigFont.fnt", .5f);

        m_status = CCLabelBMFont::create("", "chatFont.fnt");
        m_status->setPosition(170, 155);
        m_mainLayer->addChild(m_status);

        button("Record", { 65, 122 }, [this] { actions::start(Record); onClose(nullptr); });
        button("Play", { 150, 122 }, [this] { actions::start(Play); onClose(nullptr); });
        button("Stop", { 215, 122 }, [this] { actions::stop(); refresh(); });
        button("Render", { 285, 122 }, [this] { render::start(); onClose(nullptr); });

        m_name = TextInput::create(200, "Macro name", "chatFont.fnt");
        m_name->setCommonFilter(CommonFilter::Any);
        m_name->setPosition(170, 80);
        m_mainLayer->addChild(m_name);
        button("<", { 45, 80 }, [this] { browse(-1); });
        button(">", { 295, 80 }, [this] { browse(1); });

        button("Save", { 55, 35 }, [this] {
            std::string name = m_name->getString();
            // A name, not a path.
            std::erase_if(name, [](char c) { return std::string_view("\\/:*?\"<>|").contains(c); });
            if (name.ends_with(".gdr")) name.resize(name.size() - 4);
            if (name.empty()) name = "macro";
            actions::save(name);
        });
        button("Load", { 125, 35 }, [this] { if (!m_files.empty()) actions::load(m_files[m_file]); refresh(); });
        button("Folder", { 200, 35 }, [] { file::openFolder(Mod::get()->getConfigDir()); });
        button("Settings", { 285, 35 }, [] { openSettingsPopup(Mod::get(), false); });
        refresh();
        return true;
    }

public:
    static BotMenu* create() {
        auto menu = new BotMenu();
        if (menu->init()) {
            menu->autorelease();
            return menu;
        }
        delete menu;
        return nullptr;
    }
};

void openMenu() {
    // The game has to be paused, or it keeps running behind the menu.
    auto layer = PlayLayer::get();
    if (layer && !layer->m_isPaused) layer->pauseGame(false);
    if (auto menu = BotMenu::create()) menu->show();
}

class $modify(PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        auto menu = this->getChildByID("right-button-menu");
        if (!menu) return;
        auto sprite = ButtonSprite::create("Bot", "bigFont.fnt", "GJ_button_05.png", .8f);
        sprite->setScale(.6f);
        menu->addChild(CCMenuItemExt::createSpriteExtra(sprite, [](auto) { openMenu(); }));
        menu->updateLayout();
    }
};
