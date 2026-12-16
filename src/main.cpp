#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <unordered_set>
#include <vector>
using namespace geode::prelude;

namespace pf {
    // A node is one input change (press or release) at an exact physics tick.
    struct Node { int toggle = -1, death = -1, cursor = -1; std::string key; };
    std::vector<Node> stack;
    std::unordered_set<std::string> dead;   // states already proven to lead nowhere
    bool on = false, held = false, ended = true, retry = false, solved = false;
    int window = 120, speed = 1, lastTick = -1, attempts = 0;
    size_t index = 1;
    float best = 0.f;
    std::filesystem::path file;

    void save() {
        if (file.empty()) return;
        auto tmp = file; tmp += ".tmp";
        {
            std::ofstream out(tmp);
            out << window << ' ' << solved << ' ' << attempts << ' ' << best << '\n';
            for (auto& n : stack) out << n.toggle << ' ' << n.death << ' ' << n.cursor << '\n';
            if (!out) return;
        }
        std::error_code ec;
        std::filesystem::rename(tmp, file, ec);
    }
    void clear() {
        stack.assign(1, Node{});
        dead.clear();
        window = 120; solved = false; attempts = 0; best = 0;
    }
    void load(GJGameLevel* level) {
        clear();
        int id = level->m_levelID.value();
        std::string key = id ? std::to_string(id)
            : "local-" + std::to_string(std::hash<std::string>{}(std::string(level->m_levelName)));
        file = Mod::get()->getSaveDir() / (key + ".txt");
        std::ifstream in(file);
        if (!(in >> window >> solved >> attempts >> best)) return;
        std::vector<Node> loaded;
        Node n;
        while (in >> n.toggle >> n.death >> n.cursor) loaded.push_back(n);
        if (!loaded.empty()) stack = loaded;
    }
    // choose the next input sequence: change the latest tick first, then go further back
    void advance() {
        if (solved) return;
        while (stack.back().death >= 0) {
            Node& n = stack.back();
            int low = std::max({0, n.toggle + 1, n.death - window});
            if (n.cursor >= low) {
                int tick = n.cursor--;
                stack.push_back(Node{tick});
                return;
            }
            if (stack.size() == 1) {          // nothing worked: search further back
                window *= 2;
                stack.assign(1, Node{});
                dead.clear();
                return;
            }
            if (!n.key.empty()) dead.insert(n.key);
            stack.pop_back();
        }
    }
    void newRun() {
        index = 1; lastTick = -1; retry = false; ended = !on;
        if (on) advance();
    }
    void finish(int tick, float percent, bool won) {
        if (ended) return;
        ended = true;
        attempts++;
        best = std::max(best, percent);
        if (won) solved = true;
        else if (tick >= stack.back().toggle) {
            solved = false;
            stack.back().death = tick;
            stack.back().cursor = tick - 1;
        }
        save();
    }
    std::string stateKey(PlayerObject* p, int tick) {
        return fmt::format("{} {} {} {} {}{}{}{}{}{}{}{} {} {} {}", tick,
            std::lround(p->getPositionX() * 10), std::lround(p->getPositionY() * 10),
            std::lround(p->m_yVelocity * 100),
            (int)p->m_isShip, (int)p->m_isBall, (int)p->m_isBird, (int)p->m_isDart,
            (int)p->m_isRobot, (int)p->m_isSpider, (int)p->m_isSwing, (int)p->m_isUpsideDown,
            p->m_vehicleSize, p->m_playerSpeed, (int)held);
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
                bool want = pf::held, fresh = false;
                while (pf::index < pf::stack.size() && pf::stack[pf::index].toggle <= tick) {
                    want = !want;
                    fresh = pf::index == pf::stack.size() - 1 && pf::stack.back().death < 0;
                    pf::index++;
                }
                if (want != pf::held) {
                    pf::held = want;
                    this->handleButton(want, 1, true);
                }
                if (fresh) {
                    auto& n = pf::stack.back();
                    n.key = pf::stateKey(m_player1, tick);
                    if (pf::dead.count(n.key)) {   // seen before: skip this branch
                        n.death = tick;
                        n.cursor = -1;
                        pf::ended = true;
                        pf::retry = true;
                    }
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
        return PlayLayer::init(level, useReplay, dontCreateObjects);
    }
    void resetLevel() {
        if (pf::held) this->handleButton(false, 1, true);
        pf::held = false;
        PlayLayer::resetLevel();
        pf::newRun();
    }
    void destroyPlayer(PlayerObject* player, GameObject* object) {
        bool test = m_isTestMode;
        if (pf::on) m_isTestMode = true;
        PlayLayer::destroyPlayer(player, object);
        m_isTestMode = test;
        if (pf::on && !pf::ended && player->m_isDead) {
            pf::finish(static_cast<int>(m_gameState.m_currentProgress), this->getCurrentPercent(), false);
            pf::retry = true;
        }
    }
    void levelComplete() {
        bool test = m_isTestMode;
        if (pf::on) { pf::finish(pf::lastTick, 100.f, true); m_isTestMode = true; }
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
        FLAlertLayer::create("Bot", "Restart the level to apply.", "OK")->show();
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
