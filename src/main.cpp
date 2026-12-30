#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/EndLevelLayer.hpp>
#include <Geode/utils/file.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/Keyboard.hpp>

#include <gdr/gdr.hpp>
#include "ReplayStorage.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>

using namespace geode::prelude;

namespace replayvault {

constexpr double kRecordingTPS = 240.0;

class Recorder {
public:
    static Recorder& get() {
        static Recorder instance;
        return instance;
    }

    void begin(PlayLayer* layer) {
        finish();

        if (!layer || !layer->m_level || !layer->m_levelSettings) return;
        // ReplayVault deliberately records normal attempts only.
        if (layer->m_isPracticeMode) return;

        auto idOpt = layer->m_level->m_levelID;
        if (!idOpt) return;

        m_levelID = static_cast<uint32_t>(idOpt.value());
        m_levelName = layer->m_level->m_levelName;
        m_platformer = layer->m_levelSettings->m_platformerMode;
        m_active = false;
        m_lastFrame = 0;

        auto dir = replayDir();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec) {
            log::error("ReplayVault: cannot create replay directory: {}", ec.message());
            return;
        }

        if (ReplayStorage::isProtected(std::filesystem::path(Mod::get()->getSaveDir().string()), m_levelID)) return;

        m_replay = ReplayFile{};
        m_replay.author = accountName();
        m_replay.description = "ReplayVault automatic last attempt";
        m_replay.gameVersion = GEODE_COMP_GD_VERSION;
        m_replay.framerate = kRecordingTPS;
        m_replay.platformer = m_platformer;
        m_replay.ldm = layer->m_level->m_lowDetailModeToggled;
        m_replay.levelInfo.id = m_levelID;
        m_replay.levelInfo.name = m_levelName;
        m_replay.botInfo.name = "ReplayVault";
        m_replay.botInfo.version = 1;

        m_active = true;
        log::info("ReplayVault: recording level {} ({})", m_levelName, m_levelID);
    }

    void record(PlayerObject* player, PlayerButton button, bool down) {
        if (!m_active || !player) return;

        auto* layer = PlayLayer::get();
        if (!layer) return;

        bool player2 = false;
        if (player == layer->m_player1) {
            player2 = false;
        } else if (player == layer->m_player2) {
            player2 = true;
        } else {
            return;
        }

        const auto frame = currentFrame(layer);
        m_lastFrame = std::max(m_lastFrame, frame);
        const uint8_t buttonID = m_platformer
            ? static_cast<uint8_t>(button)
            : static_cast<uint8_t>(1);
        m_replay.inputs.emplace_back(frame, buttonID, player2, down);
    }

    void onDeath(PlayLayer* layer) {
        if (!m_active || !layer) return;
        const auto frame = currentFrame(layer);
        m_replay.deaths.push_back(frame);
        m_lastFrame = std::max(m_lastFrame, frame);
        finish();
    }

    void finish() {
        if (!m_active) return;
        m_active = false;

        if (m_replay.inputs.empty()) {
            log::debug("ReplayVault: empty attempt; nothing to save");
            return;
        }

        if (ReplayStorage::isProtected(std::filesystem::path(Mod::get()->getSaveDir().string()), m_levelID)) {
            log::info("ReplayVault: level {} became protected; keeping old replay", m_levelID);
            return;
        }

        m_replay.duration = static_cast<float>(m_lastFrame / kRecordingTPS);
        m_replay.sortInputs();

        auto target = replayPath(m_levelID);
        auto temporary = target;
        temporary += ".tmp";
        auto result = m_replay.exportData(temporary);
        if (result.isErr()) {
            log::error("ReplayVault: GDR2 export failed: {}", result.unwrapErr());
            std::error_code ec;
            std::filesystem::remove(temporary, ec);
            return;
        }

        std::error_code ec;
        auto backup = target;
        backup += ".backup";
        const bool hadOld = std::filesystem::exists(target);
        if (hadOld) {
            std::filesystem::remove(backup, ec);
            ec.clear();
            std::filesystem::rename(target, backup, ec);
            if (ec) {
                log::error("ReplayVault: cannot stage previous GDR2: {}", ec.message());
                std::filesystem::remove(temporary, ec);
                return;
            }
        }
        std::filesystem::rename(temporary, target, ec);
        if (ec) {
            log::error("ReplayVault: cannot commit GDR2 file: {}", ec.message());
            if (hadOld) {
                std::error_code restore;
                std::filesystem::rename(backup, target, restore);
            }
            std::error_code cleanup;
            std::filesystem::remove(temporary, cleanup);
            return;
        }
        if (hadOld) std::filesystem::remove(backup, ec);
        log::info("ReplayVault: saved GDR2 replay to {}", target.string());
    }

private:
    Recorder() = default;

    static std::filesystem::path replayDir() {
        return std::filesystem::path(Mod::get()->getSaveDir().string()) / "replays";
    }

    static std::filesystem::path replayPath(uint32_t id) {
        return replayDir() / (std::to_string(id) + ".gdr2");
    }

    static std::string accountName() {
        auto* account = GJAccountManager::sharedState();
        return account ? account->m_username : "Player";
    }

    static uint64_t currentFrame(PlayLayer* layer) {
        if (!layer) return 0;
        const double time = std::max(0.0, static_cast<double>(layer->m_gameState.m_levelTime));
        return static_cast<uint64_t>(std::llround(time * kRecordingTPS));
    }

    ReplayFile m_replay;
    uint32_t m_levelID = 0;
    std::string m_levelName;
    bool m_platformer = false;
    bool m_active = false;
    uint64_t m_lastFrame = 0;
};

static uint32_t currentLevelID() {
    auto* play = PlayLayer::get();
    if (!play || !play->m_level || !play->m_level->m_levelID) return 0;
    return static_cast<uint32_t>(play->m_level->m_levelID.value());
}

static std::filesystem::path saveRoot() {
    return std::filesystem::path(Mod::get()->getSaveDir().string());
}

static bool hasReplay(uint32_t id) {
    return id && std::filesystem::exists(ReplayStorage::replay(saveRoot(), id));
}

static void showReplayStatus(std::string const& message) {
    FLAlertLayer::create("ReplayVault", message, "OK")->show();
}

static void importReplayForCurrentLevel() {
    const auto id = currentLevelID();
    if (!id) {
        showReplayStatus("Abre un nivel antes de importar un replay.");
        return;
    }

    utils::file::FilePickOptions options;
    options.filters.push_back({"Geometry Dash replay", {"*.gdr2"}});
    static async::TaskHolder<utils::file::PickResult> pickerTask;
    pickerTask.spawn(utils::file::pick(utils::file::PickMode::OpenFile, std::move(options)),
        [id](utils::file::PickResult result) {
            if (result.isErr()) {
                showReplayStatus("No se pudo abrir el selector de archivos: " + result.unwrapErr());
                return;
            }
            auto selected = std::move(result).unwrap();
            if (!selected) return;
            const std::filesystem::path source(selected->string());
            std::string error;
            if (!ReplayStorage::importGDR2(saveRoot(), source, id, true, error)) {
                showReplayStatus("No se pudo importar el GDR2:\n" + error);
                return;
            }
            showReplayStatus("Replay importado y protegido como permanente.");
        }
    );
}

static void toggleLockCurrentLevel() {
    const auto id = currentLevelID();
    if (!id || !hasReplay(id)) {
        showReplayStatus("No hay un replay guardado para este nivel.");
        return;
    }
    const bool enable = !ReplayStorage::isLocked(saveRoot(), id);
    std::string error;
    if (!ReplayStorage::setMarker(saveRoot(), id, ".locked", enable, error)) {
        showReplayStatus("No se pudo cambiar el bloqueo: " + error);
        return;
    }
    showReplayStatus(enable ? "Nivel bloqueado: no se sobrescribirá el replay." : "Bloqueo retirado.");
}

static void togglePermanentCurrentLevel() {
    const auto id = currentLevelID();
    if (!id || !hasReplay(id)) {
        showReplayStatus("No hay un replay guardado para este nivel.");
        return;
    }
    const bool enable = !ReplayStorage::isPermanent(saveRoot(), id);
    std::string error;
    if (!ReplayStorage::setMarker(saveRoot(), id, ".permanent", enable, error)) {
        showReplayStatus("No se pudo cambiar la conservación: " + error);
        return;
    }
    showReplayStatus(enable ? "Replay marcado como permanente." : "Conservación permanente desactivada.");
}

static void toggleVictoryPreview() {
    const auto id = currentLevelID();
    if (!id || !hasReplay(id)) {
        showReplayStatus("Primero necesitas un replay guardado para este nivel.");
        return;
    }
    const bool enable = !ReplayStorage::isVictoryPreviewEnabled(saveRoot(), id);
    std::string error;
    if (!ReplayStorage::setMarker(saveRoot(), id, ".victory-preview", enable, error)) {
        showReplayStatus("No se pudo cambiar la opción: " + error);
        return;
    }
    showReplayStatus(enable ? "Botón de reproducción activado para la pantalla de victoria." : "Botón de reproducción desactivado.");
}

static void deleteCurrentReplay() {
    const auto id = currentLevelID();
    if (!id || !hasReplay(id)) {
        showReplayStatus("No hay un replay guardado para este nivel.");
        return;
    }
    std::string error;
    if (!ReplayStorage::erase(saveRoot(), id, error)) {
        showReplayStatus("No se pudo eliminar el replay: " + error);
        return;
    }
    showReplayStatus("Replay eliminado.");
}

// Read-only input timeline preview; it never injects gameplay inputs.
static void previewCurrentReplay() {
    const auto id = currentLevelID();
    if (!id || !hasReplay(id)) {
        showReplayStatus("No hay un replay para reproducir.");
        return;
    }
    auto parsed = ReplayFile::importData(ReplayStorage::replay(saveRoot(), id));
    if (parsed.isErr()) {
        showReplayStatus("No se pudo leer el replay: " + parsed.unwrapErr());
        return;
    }
    auto replay = std::move(parsed).unwrap();
    std::string report = "Vista visual de inputs (solo lectura)\n";
    report += "Nivel: " + replay.levelInfo.name + "\n";
    report += "Duración: " + std::to_string(replay.duration) + " s\n";
    report += "Eventos: " + std::to_string(replay.inputs.size()) + "\n\n";
    const size_t count = std::min<size_t>(replay.inputs.size(), 36);
    for (size_t i = 0; i < count; ++i) {
        auto const& input = replay.inputs[i];
        report += std::to_string(input.frame) + "f  ";
        report += input.down ? "PULSAR" : "SOLTAR";
        report += input.player2 ? "  P2\n" : "  P1\n";
    }
    if (replay.inputs.size() > count) {
        report += "... y " + std::to_string(replay.inputs.size() - count) + " eventos más.";
    }
    report += "\n\nNo se ejecuta la partida ni se mueve el jugador.";
    showReplayStatus(report);
}

static CCMenuItemSpriteExtra* makeButton(char const* title, CCObject* target, SEL_MenuHandler callback) {
    return CCMenuItemSpriteExtra::create(
        ButtonSprite::create(title, 120, true, "goldFont.fnt", "GJ_button_01.png", 30.f, 0.6f),
        target, callback
    );
}

} // namespace replayvault

class $modify(ReplayVaultPlayerObject, PlayerObject) {
    bool pushButton(PlayerButton button) {
        const bool result = PlayerObject::pushButton(button);
        replayvault::Recorder::get().record(this, button, true);
        return result;
    }

    bool releaseButton(PlayerButton button) {
        const bool result = PlayerObject::releaseButton(button);
        replayvault::Recorder::get().record(this, button, false);
        return result;
    }
};

class $modify(ReplayVaultPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        const bool result = PlayLayer::init(level, dontCreateObjects);
        if (result) replayvault::Recorder::get().begin(this);
        return result;
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        replayvault::Recorder::get().begin(this);
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        PlayLayer::destroyPlayer(player, object);
        replayvault::Recorder::get().onDeath(this);
    }

    void levelComplete() {
        replayvault::Recorder::get().finish();
        PlayLayer::levelComplete();
    }

    void onQuit() {
        replayvault::Recorder::get().finish();
        PlayLayer::onQuit();
    }
};

class $modify(ReplayVaultPauseLayer, PauseLayer) {
    struct Fields { CCLayerColor* replayVaultPanel = nullptr; };

    void customSetup() {
        PauseLayer::customSetup();

        // Invisible 44x44 touch target in the bottom-left corner.
        auto hitbox = CCLayerColor::create(ccc4(255, 255, 255, 255), 44.f, 44.f);
        hitbox->setOpacity(0);
        auto accessMenu = CCMenu::create();
        accessMenu->setPosition({25.f, 25.f});
        auto accessButton = CCMenuItemSpriteExtra::create(
            hitbox, this, menu_selector(ReplayVaultPauseLayer::onReplayVaultPanel)
        );
        accessMenu->addChild(accessButton);
        this->addChild(accessMenu, 10000);

        // Keyboard shortcut. This only toggles the panel while the pause layer is active.
        this->addEventListener(KeyboardInputEvent(), [this](KeyboardInputData& data) {
            if (data.key == KEY_Y && data.action == KeyboardInputData::Action::Press) {
                this->toggleReplayVaultPanel();
            }
            return false;
        });
    }

    void onReplayVaultPanel(CCObject*) {
        this->toggleReplayVaultPanel();
    }

    void toggleReplayVaultPanel() {
        if (m_fields->replayVaultPanel) {
            m_fields->replayVaultPanel->removeFromParentAndCleanup(true);
            m_fields->replayVaultPanel = nullptr;
            return;
        }

        const auto win = CCDirector::sharedDirector()->getWinSize();
        constexpr float panelW = 278.f;
        constexpr float panelH = 190.f;

        // Fully opaque compact panel, inspired by desktop mod menus.
        auto panel = CCLayerColor::create(ccc4(24, 27, 34, 255), panelW, panelH);
        panel->setPosition({(win.width - panelW) / 2.f, (win.height - panelH) / 2.f});
        panel->setZOrder(10001);
        this->addChild(panel);
        m_fields->replayVaultPanel = panel;

        auto title = CCLabelBMFont::create("REPLAYVAULT", "bigFont.fnt");
        title->setScale(0.52f);
        title->setAnchorPoint({0.f, 0.5f});
        title->setPosition({12.f, panelH - 19.f});
        panel->addChild(title);

        const auto id = replayvault::currentLevelID();
        const bool exists = replayvault::hasReplay(id);
        std::string status = "LEVEL " + std::to_string(id);
        status += exists ? "  |  GDR2: SAVED" : "  |  GDR2: EMPTY";
        status += replayvault::ReplayStorage::isLocked(replayvault::saveRoot(), id) ? "  |  LOCKED" : "";
        status += replayvault::ReplayStorage::isPermanent(replayvault::saveRoot(), id) ? "  |  PERMANENT" : "";

        auto statusLabel = CCLabelBMFont::create(status.c_str(), "chatFont.fnt");
        statusLabel->setScale(0.43f);
        statusLabel->setAnchorPoint({0.f, 0.5f});
        statusLabel->setPosition({12.f, panelH - 43.f});
        panel->addChild(statusLabel);

        auto menu = CCMenu::create();
        menu->setPosition({panelW / 2.f, 78.f});
        panel->addChild(menu);

        auto add = [&](char const* label, SEL_MenuHandler callback, float x, float y) {
            auto* button = replayvault::makeButton(label, this, callback);
            button->setScale(0.58f);
            button->setPosition({x, y});
            menu->addChild(button);
        };

        add("Inputs", menu_selector(ReplayVaultPauseLayer::onReplayVaultPreview), -67.f, 43.f);
        add(replayvault::ReplayStorage::isLocked(replayvault::saveRoot(), id) ? "Unlock" : "Lock",
            menu_selector(ReplayVaultPauseLayer::onReplayVaultLock), 67.f, 43.f);
        add(replayvault::ReplayStorage::isPermanent(replayvault::saveRoot(), id) ? "Unprotect" : "Permanent",
            menu_selector(ReplayVaultPauseLayer::onReplayVaultPermanent), -67.f, 0.f);
        add("Import GDR2", menu_selector(ReplayVaultPauseLayer::onReplayVaultImport), 67.f, 0.f);
        add("Victory button", menu_selector(ReplayVaultPauseLayer::onReplayVaultVictoryToggle), -67.f, -43.f);
        add("Delete", menu_selector(ReplayVaultPauseLayer::onReplayVaultDelete), 67.f, -43.f);

        auto closeMenu = CCMenu::create();
        closeMenu->setPosition({panelW - 13.f, panelH - 13.f});
        auto closeLabel = CCLabelBMFont::create("x", "bigFont.fnt");
        closeLabel->setScale(0.55f);
        closeMenu->addChild(CCMenuItemLabel::create(
            closeLabel, this, menu_selector(ReplayVaultPauseLayer::onReplayVaultClose)
        ));
        panel->addChild(closeMenu);
    }

    void onReplayVaultClose(CCObject*) {
        if (m_fields->replayVaultPanel) {
            m_fields->replayVaultPanel->removeFromParentAndCleanup(true);
            m_fields->replayVaultPanel = nullptr;
        }
    }

    void onReplayVaultPreview(CCObject*) { replayvault::previewCurrentReplay(); }
    void onReplayVaultLock(CCObject*) { replayvault::toggleLockCurrentLevel(); }
    void onReplayVaultPermanent(CCObject*) { replayvault::togglePermanentCurrentLevel(); }
    void onReplayVaultVictoryToggle(CCObject*) { replayvault::toggleVictoryPreview(); }
    void onReplayVaultDelete(CCObject*) { replayvault::deleteCurrentReplay(); }
    void onReplayVaultImport(CCObject*) { replayvault::importReplayForCurrentLevel(); }
};
class $modify(ReplayVaultEndLevelLayer, EndLevelLayer) {
    void customSetup() {
        EndLevelLayer::customSetup();
        auto* play = PlayLayer::get();
        if (!play || !play->m_level || !play->m_level->m_levelID) return;
        const auto id = static_cast<uint32_t>(play->m_level->m_levelID.value());
        if (!replayvault::hasReplay(id)
            || !replayvault::ReplayStorage::isVictoryPreviewEnabled(replayvault::saveRoot(), id)) {
            return;
        }
        auto menu = CCMenu::create();
        menu->setPosition({
            CCDirector::sharedDirector()->getWinSize().width / 2.f,
            CCDirector::sharedDirector()->getWinSize().height * 0.22f
        });
        menu->addChild(replayvault::makeButton(
            "ReplayVault: ver replay", this,
            menu_selector(ReplayVaultEndLevelLayer::onReplayVaultVictoryPreview)
        ));
        this->addChild(menu, 100);
    }

    void onReplayVaultVictoryPreview(CCObject*) {
        replayvault::previewCurrentReplay();
    }
};

$on_mod(Loaded) {
    log::info("ReplayVault 0.4.0 loaded (GDR2 import, per-level protection and read-only input preview).");
}
