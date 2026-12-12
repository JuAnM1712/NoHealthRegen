// NoHealthRegen - SKSE plugin (CommonLibSSE-NG)
// Sets the player's base HealRate to zero (no natural health regeneration).
// Potions, healing spells and food keep working normally.
// Optional in-game menu via SKSE Menu Framework (if installed).

#include "pch.h"

#include <spdlog/sinks/basic_file_sink.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "SKSEMenuFramework.h"

namespace
{
    constexpr auto kIniPath = "Data/SKSE/Plugins/NoHealthRegen.ini";

    std::atomic<bool> g_enabled{ true };         // true = no natural regen
    std::atomic<bool> g_restorePending{ false }; // restore normal HealRate once
    std::atomic<bool> g_loopStarted{ false };
    float g_normalRate = 0.7f;                   // HealRate used when disabled
    int   g_intervalMs = 1000;                   // re-apply interval

    void SetupLog()
    {
        auto path = SKSE::log::log_directory();
        if (!path) {
            return;
        }
        *path /= "NoHealthRegen.log";
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true);
        auto logger = std::make_shared<spdlog::logger>("global log", std::move(sink));
        spdlog::set_default_logger(std::move(logger));
        spdlog::set_level(spdlog::level::info);
        spdlog::flush_on(spdlog::level::info);
    }

    std::string Trim(std::string s)
    {
        const char* ws = " \t\r\n";
        s.erase(0, s.find_first_not_of(ws));
        s.erase(s.find_last_not_of(ws) + 1);
        return s;
    }

    // Very simple .ini parser (key=value, ignores [sections] and ; comments)
    void LoadConfig()
    {
        std::ifstream file(kIniPath);
        if (!file.is_open()) {
            spdlog::warn("NoHealthRegen.ini not found, using defaults");
            return;
        }

        std::string line;
        while (std::getline(file, line)) {
            line = Trim(line);
            if (line.empty() || line[0] == ';' || line[0] == '[') {
                continue;
            }
            const auto eq = line.find('=');
            if (eq == std::string::npos) {
                continue;
            }
            const auto key = Trim(line.substr(0, eq));
            const auto val = Trim(line.substr(eq + 1));

            try {
                if (key == "Enabled") {
                    g_enabled = (val == "1" || val == "true" || val == "True");
                } else if (key == "NormalHealRate") {
                    g_normalRate = std::stof(val);
                } else if (key == "IntervalMs") {
                    g_intervalMs = (std::max)(100, std::stoi(val));
                }
            } catch (...) {
                spdlog::warn("invalid value for {} in .ini", key);
            }
        }
        spdlog::info("config: Enabled={} NormalHealRate={} IntervalMs={}",
            g_enabled.load(), g_normalRate, g_intervalMs);
    }

    // Rewrites only the Enabled= line, keeping the rest of the file.
    void SaveEnabled(bool enabled)
    {
        std::vector<std::string> lines;
        {
            std::ifstream in(kIniPath);
            std::string line;
            while (std::getline(in, line)) {
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                lines.push_back(line);
            }
        }

        const std::string newLine = std::string("Enabled=") + (enabled ? "1" : "0");
        bool replaced = false;
        for (auto& l : lines) {
            const auto t = Trim(l);
            if (t.rfind("Enabled", 0) == 0 && t.find('=') != std::string::npos) {
                l = newLine;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            lines.push_back("[General]");
            lines.push_back(newLine);
        }

        std::ofstream out(kIniPath, std::ios::trunc);
        for (const auto& l : lines) {
            out << l << "\n";
        }
    }

    void Apply()
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->Is3DLoaded()) {
            return;
        }

        auto* avo = player->AsActorValueOwner();
        const float current = avo->GetBaseActorValue(RE::ActorValue::kHealRate);

        if (g_enabled) {
            if (current != 0.0f) {
                avo->SetBaseActorValue(RE::ActorValue::kHealRate, 0.0f);
                spdlog::info("HealRate base: {} -> 0", current);
            }
        } else if (g_restorePending.exchange(false)) {
            avo->SetBaseActorValue(RE::ActorValue::kHealRate, g_normalRate);
            spdlog::info("HealRate base restored: {} -> {}", current, g_normalRate);
        }
    }

    void QueueApply()
    {
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([] { Apply(); });
        }
    }

    // Re-applies periodically in case other mods change the value.
    void StartLoop()
    {
        if (g_loopStarted.exchange(true)) {
            return;
        }
        std::thread([] {
            while (true) {
                std::this_thread::sleep_for(std::chrono::milliseconds(g_intervalMs));
                QueueApply();
            }
        }).detach();
    }

    void SetEnabled(bool enabled)
    {
        g_enabled = enabled;
        if (!enabled) {
            g_restorePending = true;
        }
        SaveEnabled(enabled);
        QueueApply();
        spdlog::info("toggled from menu: Enabled={}", enabled);
    }

    // ---- SKSE Menu Framework page ----
    void __stdcall RenderMenu()
    {
        bool enabled = g_enabled.load();

        ImGuiMCP::SeparatorText("No Health Regen");
        if (ImGuiMCP::Checkbox("Remove natural health regeneration", &enabled)) {
            SetEnabled(enabled);
        }
        ImGuiMCP::TextWrapped(
            "ON: the player's health no longer regenerates by itself. "
            "OFF: the normal health regeneration is restored. "
            "Potions, food and healing spells always work.");
    }

    void RegisterMenu()
    {
        if (!SKSEMenuFramework::IsInstalled()) {
            spdlog::info("SKSE Menu Framework not installed; menu disabled (use the .ini)");
            return;
        }
        SKSEMenuFramework::SetSection("No Health Regen");
        SKSEMenuFramework::AddSectionItem("Settings", RenderMenu);
        spdlog::info("menu registered");
    }

    void OnMessage(SKSE::MessagingInterface::Message* msg)
    {
        switch (msg->type) {
        case SKSE::MessagingInterface::kDataLoaded:
            StartLoop();
            break;
        case SKSE::MessagingInterface::kPostLoadGame:
        case SKSE::MessagingInterface::kNewGame:
            if (!g_enabled) {
                g_restorePending = true;
            }
            Apply();
            break;
        default:
            break;
        }
    }
}

SKSE_PLUGIN_LOAD(const SKSE::LoadInterface* skse)
{
    SKSE::Init(skse);
    SetupLog();
    LoadConfig();

    SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
    RegisterMenu();
    spdlog::info("NoHealthRegen loaded");
    return true;
}
