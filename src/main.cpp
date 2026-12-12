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

    std::atomic<bool> g_loopStarted{ false };
    int g_intervalMs = 1000;  // re-apply interval

    // One regeneration stat (health, magicka, ...) controlled by the plugin.
    struct Stat
    {
        Stat(const char* a_enabledKey, const char* a_rateKey, const char* a_label,
             RE::ActorValue a_av, bool a_enabled, float a_normalRate) :
            enabledKey(a_enabledKey), rateKey(a_rateKey), label(a_label),
            av(a_av), enabled(a_enabled), normalRate(a_normalRate)
        {}

        const char*       enabledKey;     // .ini key: true = no natural regen
        const char*       rateKey;        // .ini key: rate restored when disabled
        const char*       label;          // menu text
        RE::ActorValue    av;
        std::atomic<bool> enabled;
        std::atomic<bool> restorePending{ false };  // restore normal rate once
        float             normalRate;
    };

    Stat g_health{ "Enabled", "NormalHealRate", "Remove natural health regeneration",
                   RE::ActorValue::kHealRate, true, 0.7f };
    Stat g_magicka{ "MagickaEnabled", "NormalMagickaRate", "Remove natural magicka regeneration",
                    RE::ActorValue::kMagickaRate, false, 3.0f };
    Stat* const g_stats[] = { &g_health, &g_magicka };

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
                if (key == "IntervalMs") {
                    g_intervalMs = (std::max)(100, std::stoi(val));
                }
                for (auto* st : g_stats) {
                    if (key == st->enabledKey) {
                        st->enabled = (val == "1" || val == "true" || val == "True");
                    } else if (key == st->rateKey) {
                        st->normalRate = std::stof(val);
                    }
                }
            } catch (...) {
                spdlog::warn("invalid value for {} in .ini", key);
            }
        }
        spdlog::info("config: health={} (normal {}), magicka={} (normal {}), IntervalMs={}",
            g_health.enabled.load(), g_health.normalRate,
            g_magicka.enabled.load(), g_magicka.normalRate, g_intervalMs);
    }

    // Rewrites only the line "key=" (or adds it), keeping the rest of the file.
    void SaveSetting(const std::string& key, bool enabled)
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

        const std::string newLine = key + "=" + (enabled ? "1" : "0");
        bool replaced = false;
        for (auto& l : lines) {
            const auto t = Trim(l);
            const auto eq = t.find('=');
            if (eq != std::string::npos && Trim(t.substr(0, eq)) == key) {
                l = newLine;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            lines.push_back(newLine);
        }

        std::ofstream out(kIniPath, std::ios::trunc);
        for (const auto& l : lines) {
            out << l << "\n";
        }
    }

    void ApplyStat(RE::ActorValueOwner* avo, Stat& st)
    {
        const float current = avo->GetBaseActorValue(st.av);

        if (st.enabled) {
            if (current != 0.0f) {
                avo->SetBaseActorValue(st.av, 0.0f);
                spdlog::info("{} base: {} -> 0", st.rateKey, current);
            }
        } else if (st.restorePending.exchange(false)) {
            avo->SetBaseActorValue(st.av, st.normalRate);
            spdlog::info("{} base restored: {} -> {}", st.rateKey, current, st.normalRate);
        }
    }

    void Apply()
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->Is3DLoaded()) {
            return;
        }

        auto* avo = player->AsActorValueOwner();
        for (auto* st : g_stats) {
            ApplyStat(avo, *st);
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

    void SetEnabled(Stat& st, bool enabled)
    {
        st.enabled = enabled;
        if (!enabled) {
            st.restorePending = true;
        }
        SaveSetting(st.enabledKey, enabled);
        QueueApply();
        spdlog::info("toggled from menu: {}={}", st.enabledKey, enabled);
    }

    // ---- SKSE Menu Framework page ----
    void __stdcall RenderMenu()
    {
        ImGuiMCP::SeparatorText("No Health Regen");

        for (auto* st : g_stats) {
            bool enabled = st->enabled.load();
            if (ImGuiMCP::Checkbox(st->label, &enabled)) {
                SetEnabled(*st, enabled);
            }
        }

        ImGuiMCP::TextWrapped(
            "Checked: that stat no longer regenerates by itself. "
            "Unchecked: the normal regeneration is restored. "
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
            for (auto* st : g_stats) {
                if (!st->enabled) {
                    st->restorePending = true;
                }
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
