#pragma once

#include <gdr/gdr.hpp>
#include <filesystem>
#include <fstream>
#include <cstdint>
#include <string>
#include <system_error>
#include <vector>

namespace replayvault {

struct ReplayFile final : gdr::Replay<ReplayFile, gdr::Input<>> {
    ReplayFile() : Replay("ReplayVault", 1) {}
};

// Storage-only API. UI actions can call these without touching gameplay state.
class ReplayStorage {
public:
    static std::filesystem::path directory(std::filesystem::path const& root) {
        return root / "replays";
    }
    static std::filesystem::path replay(std::filesystem::path const& root, uint32_t id) {
        return directory(root) / (std::to_string(id) + ".gdr2");
    }
    static std::filesystem::path marker(std::filesystem::path const& root, uint32_t id, char const* suffix) {
        return directory(root) / (std::to_string(id) + suffix);
    }
    static bool isLocked(std::filesystem::path const& root, uint32_t id) {
        return std::filesystem::exists(marker(root, id, ".locked"));
    }
    static bool isPermanent(std::filesystem::path const& root, uint32_t id) {
        return std::filesystem::exists(marker(root, id, ".permanent"));
    }
    static bool isVictoryPreviewEnabled(std::filesystem::path const& root, uint32_t id) {
        return std::filesystem::exists(marker(root, id, ".victory-preview"));
    }
    static bool isProtected(std::filesystem::path const& root, uint32_t id) {
        return isLocked(root, id) || isPermanent(root, id);
    }
    static bool setMarker(std::filesystem::path const& root, uint32_t id, char const* suffix, bool enabled, std::string& error) {
        std::error_code ec;
        auto dir = directory(root);
        std::filesystem::create_directories(dir, ec);
        if (ec) { error = ec.message(); return false; }
        auto path = marker(root, id, suffix);
        if (enabled) {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            if (!file) { error = "No se pudo crear el marcador"; return false; }
            file << "ReplayVault\n";
            if (!file) { error = "No se pudo escribir el marcador"; return false; }
        } else {
            std::filesystem::remove(path, ec);
            if (ec) { error = ec.message(); return false; }
        }
        return true;
    }
    static bool importGDR2(std::filesystem::path const& root, std::filesystem::path const& source,
                           uint32_t expectedLevelID, bool permanent, std::string& error) {
        auto parsed = ReplayFile::importData(source);
        if (parsed.isErr()) { error = parsed.unwrapErr(); return false; }
        auto replayData = std::move(parsed).unwrap();
        if (replayData.levelInfo.id != expectedLevelID) {
            error = "El ID del nivel del GDR2 no coincide con el nivel seleccionado";
            return false;
        }
        if (replayData.inputs.empty()) { error = "El GDR2 no contiene inputs"; return false; }

        std::error_code ec;
        auto dir = directory(root);
        std::filesystem::create_directories(dir, ec);
        if (ec) { error = ec.message(); return false; }
        auto target = replay(root, expectedLevelID);
        auto temporary = target; temporary += ".importing";
        auto backup = target; backup += ".backup";
        auto written = replayData.exportData(temporary);
        if (written.isErr()) { error = written.unwrapErr(); std::filesystem::remove(temporary, ec); return false; }

        bool hadOld = std::filesystem::exists(target);
        if (hadOld) {
            std::filesystem::remove(backup, ec); ec.clear();
            std::filesystem::rename(target, backup, ec);
            if (ec) { error = "No se pudo apartar el replay anterior: " + ec.message(); std::filesystem::remove(temporary, ec); return false; }
        }
        std::filesystem::rename(temporary, target, ec);
        if (ec) {
            error = "No se pudo instalar el GDR2: " + ec.message();
            if (hadOld) { std::error_code restore; std::filesystem::rename(backup, target, restore); }
            std::filesystem::remove(temporary, ec);
            return false;
        }
        if (hadOld) std::filesystem::remove(backup, ec);
        if (!setMarker(root, expectedLevelID, ".permanent", permanent, error)) return false;
        // Importing intentionally clears a lock: the user explicitly selected this file.
        if (!setMarker(root, expectedLevelID, ".locked", false, error)) return false;
        return true;
    }
    static bool erase(std::filesystem::path const& root, uint32_t id, std::string& error) {
        std::error_code ec;
        std::filesystem::remove(replay(root, id), ec);
        if (ec) { error = ec.message(); return false; }
        std::filesystem::remove(marker(root, id, ".locked"), ec); ec.clear();
        std::filesystem::remove(marker(root, id, ".permanent"), ec);
        if (ec) { error = ec.message(); return false; }
        std::filesystem::remove(marker(root, id, ".victory-preview"), ec);
        if (ec) { error = ec.message(); return false; }
        return true;
    }
};

} // namespace replayvault
