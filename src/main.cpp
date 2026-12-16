#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <vector>
using namespace geode::prelude;

namespace pf {
    // A node is one input change (press or release) at an exact physics tick.
    struct Node { int toggle = -1, death = -1, cursor = -1, pass = 0; long x = 0, y = 0; };
    std::vector<Node> stack;
    bool on = false, held = false, ended = true, retry = false, solved = false;
    int window = 120, speed = 1, lastTick = -1, attempts = 0, releaseAt = -1;
    size_t index = 1;
    float best = 0.f;
    std::filesystem::path file;

    void save() {
        if (file.empty()) return;
        auto tmp = file; tmp += ".tmp";
        {
            std::ofstream out(tmp);
            out << window << ' ' << solved << ' ' << attempts << ' ' << best << '\n';
            for (auto& n : stack) out << n.toggle << ' ' << n.death << ' ' << n.cursor << ' ' << n.pass << ' ' << n.x << ' ' << n.y << '\n';
            if (!out) return;
        }
        std::error_code ec;
        std::filesystem::rename(tmp, file, ec);
    }
    void clear() {
        stack.assign(1, Node{});
        window = 120; solved = false; attempts = 0; best = 0;
    }
    void load(GJGameLevel* level) {
        clear();
        int id = level->m_levelID.value();
        std::string key = id ? std::to_string(id)
            : "local-" + std::to_string(std::hash<std::string>{}(std::string(level->m_levelName)));
        file = Mod::get()->getSaveDir() / (key + "-v2.txt");
        std::ifstream in(file);
        if (!(in >> window >> solved >> attempts >> best)) return;
        std::vector<Node> loaded;
        Node n;
        while (in >> n.toggle >> n.death >> n.cursor >> n.pass >> n.x >> n.y) loaded.push_back(n);
        if (!loaded.empty()) stack = loaded;
    }
    // Try the latest ticks first: every 4th tick, then the ones in between.
    void advance() {
        if (solved) return;
        while (stack.back().death >= 0) {
            Node& n = stack.back();
            int low = std::max({0, n.toggle + 1, n.death - window});
            if (n.pass < 3) {
                if (n.cursor >= low) {
                    int tick = n.cursor;
                    n.cursor -= n.pass == 2 ? 2 : 4;
                    stack.push_back(Node{tick});
                    return;
                }
                n.pass++;
                n.cursor = n.death - (n.pass == 1 ? 3 : 2);
                continue;
            }
            if (stack.size() == 1) {          // nothing worked: search further back
                window *= 2;
                stack.assign(1, Node{});
                return;
            }
            stack.pop_back();
        }
    }
    void newRun() {
        index = 1; lastTick = -1; releaseAt = -1; retry = false; ended = !on;
        if (on) advance();
    }
    void finish(int tick, float percent, bool won, long x, long y) {
        if (ended) return;
        ended = true;
        attempts++;
        best = std::max(best, percent);
        if (won) solved = true;
        else if (tick >= stack.back().toggle) {
            solved = false;
            auto& n = stack.back();
            n.death = tick; n.cursor = tick - 1; n.pass = 0; n.x = x; n.y = y;
            if (stack.size() > 1) {
                auto& parent = stack[stack.size() - 2];
                // the input changed nothing, so there is nothing to build on
                if (parent.death == tick && parent.x == x && parent.y == y) n.pass = 3;
            }
        }
        save();
    }
}

class $modify(GJBaseGameLayer) {
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto pl = PlayLayer::get();
        if (pf::on && !pf::ended && pl && static_cast<GJBaseGameLayer*>(pl) == this
            && !m_isPracticeMode && !m_isPlatformer && m_player1 && !m_player1->m_isDead) {
            int tick = static_cast<int>(m_gameState.m_currentProgress);
            if (tick > pf::lastTick) {
                pf::lastTick = tick;
                auto button = [&](bool down) {
                    if (down == pf::held) return;
                    pf::held = down;
                    this->handleButton(down, 1, true);
                };
                if (pf::releaseAt >= 0 && tick >= pf::releaseAt) {
                    pf::releaseAt = -1;
                    button(false);
                }
                while (pf::index < pf::stack.size() && pf::stack[pf::index].toggle <= tick) {
                    auto p = m_player1;
                    if (p->m_isShip || p->m_isDart || p->m_isRobot) {
                        pf::releaseAt = -1;
                        button(!pf::held);          // hold modes: press or let go
                    } else {
                        button(false);
                        button(true);               // other modes: a short tap
                        pf::releaseAt = tick + 2;
                    }
                    pf::index++;
                }
            }
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
};

class $modify(PlayLayer) {
    bool init(GJGameLevel* level, bool useReplay, bool dontCreateObjects) {
        pf::on = Mod::get()->getSavedValue<bool>("on", false);
        pf::speed = std::clamp(Mod::get()->getSavedValue<int>("speed", 1), 1, 16);
        pf::held = false;
        pf::load(level);
        pf::newRun();
        if (!PlayLayer::init(level, useReplay, dontCreateObjects)) return false;
        auto label = CCLabelBMFont::create("", "bigFont.fnt");
        label->setID("status"_spr);
        label->setScale(.4f);
        auto size = CCDirector::get()->getWinSize();
        label->setPosition({size.width / 2.f, size.height - 30.f});
        this->addChild(label, 1000);
        this->showStatus();
        return true;
    }
    void showStatus() {
        auto label = static_cast<CCLabelBMFont*>(this->getChildByID("status"_spr));
        if (!label) return;
        std::string text = !pf::on ? "Bot off"
            : (m_isPracticeMode || m_isPlatformer) ? "Bot does not work in practice or platformer"
            : fmt::format("Bot on - attempt {} - best {:.1f}%", pf::attempts + 1, pf::best);
        label->setString(text.c_str());
    }
    void resetLevel() {
        if (pf::held) this->handleButton(false, 1, true);
        pf::held = false;
        PlayLayer::resetLevel();
        pf::newRun();
        this->showStatus();
    }
    void destroyPlayer(PlayerObject* player, GameObject* object) {
        bool test = m_isTestMode;
        if (pf::on) m_isTestMode = true;
        PlayLayer::destroyPlayer(player, object);
        m_isTestMode = test;
        if (pf::on && !pf::ended && player->m_isDead) {
            pf::finish(static_cast<int>(m_gameState.m_currentProgress), this->getCurrentPercent(), false,
                std::lround(player->getPositionX() * 10), std::lround(player->getPositionY() * 10));
            pf::retry = true;
        }
    }
    void levelComplete() {
        bool test = m_isTestMode;
        if (pf::on) { pf::finish(pf::lastTick, 100.f, true, 0, 0); m_isTestMode = true; }
        PlayLayer::levelComplete();
        m_isTestMode = test;
    }
    void onQuit() {
        pf::save();
        pf::on = false; pf::retry = false;
        PlayLayer::onQuit();
    }
};

class $modify(BotPause, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        auto menu = CCMenu::create();
        menu->setPosition({CCDirector::get()->getWinSize().width / 2.f, 20.f});
        auto make = [&](std::string const& text, SEL_MenuHandler fn, float x) {
            auto sprite = ButtonSprite::create(text.c_str());
            sprite->setScale(.5f);
            auto button = CCMenuItemSpriteExtra::create(sprite, this, fn);
            button->setPosition({x, 0.f});
            menu->addChild(button);
        };
        make(pf::on ? "Bot: on" : "Bot: off", menu_selector(BotPause::onBot), -150.f);
        make(fmt::format("Speed: {}x", pf::speed), menu_selector(BotPause::onSpeed), -50.f);
        make("Stats", menu_selector(BotPause::onStats), 50.f);
        make("Erase", menu_selector(BotPause::onErase), 150.f);
        this->addChild(menu, 100);
    }
    void relabel(CCObject* sender, std::string const& text) {
        auto button = static_cast<CCMenuItemSpriteExtra*>(sender);
        static_cast<ButtonSprite*>(button->getNormalImage())->setString(text.c_str());
    }
    void onBot(CCObject* sender) {
        pf::on = !pf::on;
        pf::ended = true;
        Mod::get()->setSavedValue("on", pf::on);
        this->relabel(sender, pf::on ? "Bot: on" : "Bot: off");
        this->onRestart(nullptr);   // restart right away so the change applies
    }
    void onSpeed(CCObject* sender) {
        pf::speed = pf::speed >= 16 ? 1 : pf::speed * 2;
        Mod::get()->setSavedValue("speed", pf::speed);
        this->relabel(sender, fmt::format("Speed: {}x", pf::speed));
    }
    void onStats(CCObject*) {
        auto text = fmt::format("Attempts: {}\nBest: {:.1f}%\nInputs: {}\nSolved: {}",
            pf::attempts, pf::best, pf::stack.size() - 1, pf::solved ? "yes" : "no");
        FLAlertLayer::create("Bot stats", text.c_str(), "OK")->show();
    }
    void onErase(CCObject*) {
        pf::clear();
        pf::ended = true;
        pf::save();
        FLAlertLayer::create("Bot", "Erased. Restart the level.", "OK")->show();
    }
};

class $modify(CCScheduler) {
    void update(float dt) {
        auto pl = PlayLayer::get();
        bool active = pf::on && pl && !pl->m_isPaused;
        CCScheduler::update(active ? dt * pf::speed : dt);
        if (pf::retry && PlayLayer::get()) {
            pf::retry = false;
            PlayLayer::get()->resetLevel();
        }
    }
};
