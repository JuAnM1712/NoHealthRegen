// NoHealthRegen - plugin SKSE (CommonLibSSE-NG)
// Zera a regeneração natural de vida do jogador (ActorValue HealRate).
// Poções, magias de cura e comida continuam funcionando normalmente.

#include "pch.h"

#include <spdlog/sinks/basic_file_sink.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <string>
#include <thread>

namespace
{
    struct Config
    {
        bool  enabled = true;        // true = sem regeneração; false = restaura o valor normal
        float normalRate = 0.7f;     // HealRate usado ao desativar (valor padrão do jogo)
        int   intervalMs = 1000;     // de quanto em quanto tempo reaplicar
    };

    Config g_cfg;
    std::atomic<bool> g_loopStarted{ false };

    void SetupLog()
    {
        auto path = SKSE::log::log_directory();
        if (!path) {
            return;
        }
        *path /= "NoHealthRegen.log";
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->native(), true);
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

    // Parser de .ini bem simples (chave=valor, ignora [seções] e ; comentários)
    void LoadConfig()
    {
        std::ifstream file("Data/SKSE/Plugins/NoHealthRegen.ini");
        if (!file.is_open()) {
            spdlog::warn("NoHealthRegen.ini nao encontrado, usando valores padrao");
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
                    g_cfg.enabled = (val == "1" || val == "true" || val == "True");
                } else if (key == "NormalHealRate") {
                    g_cfg.normalRate = std::stof(val);
                } else if (key == "IntervalMs") {
                    g_cfg.intervalMs = (std::max)(100, std::stoi(val));
                }
            } catch (...) {
                spdlog::warn("valor invalido para {} no .ini", key);
            }
        }
        spdlog::info("config: Enabled={} NormalHealRate={} IntervalMs={}",
            g_cfg.enabled, g_cfg.normalRate, g_cfg.intervalMs);
    }

    void Apply()
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->Is3DLoaded()) {
            return;
        }

        auto* avo = player->AsActorValueOwner();
        const float target = g_cfg.enabled ? 0.0f : g_cfg.normalRate;
        const float current = avo->GetBaseActorValue(RE::ActorValue::kHealRate);

        if (current != target) {
            avo->SetBaseActorValue(RE::ActorValue::kHealRate, target);
            spdlog::info("HealRate base: {} -> {}", current, target);
        }
    }

    // Reaplica periodicamente, caso outro mod ou efeito altere o valor.
    // Só roda quando Enabled=true; com Enabled=false o valor é restaurado uma vez por carregamento.
    void StartLoop()
    {
        if (!g_cfg.enabled || g_loopStarted.exchange(true)) {
            return;
        }
        std::thread([] {
            while (true) {
                std::this_thread::sleep_for(std::chrono::milliseconds(g_cfg.intervalMs));
                if (auto* tasks = SKSE::GetTaskInterface()) {
                    tasks->AddTask([] { Apply(); });
                }
            }
        }).detach();
    }

    void OnMessage(SKSE::MessagingInterface::Message* msg)
    {
        switch (msg->type) {
        case SKSE::MessagingInterface::kDataLoaded:
            StartLoop();
            break;
        case SKSE::MessagingInterface::kPostLoadGame:
        case SKSE::MessagingInterface::kNewGame:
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
    spdlog::info("NoHealthRegen carregado");
    return true;
}
