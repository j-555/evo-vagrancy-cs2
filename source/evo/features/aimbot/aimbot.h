#pragma once
#include "lagcomp.h"
#include <atomic>
#include <mutex>
#include <memory>
namespace Aimbot {
    enum class Status {Unavailable,Ready};
    struct Snapshot {Config::aimbot_t settings;Config::movement_t movement;bool legitHeld=false,menuOpen=false,inputAvailable=false;};
    inline std::mutex settingsLock;
    inline Snapshot settingsSnapshot{};
    inline std::atomic<Status> status{Status::Unavailable};
    inline std::atomic<const char*> failureReason{"not initialized"};
    inline std::atomic<const char*> historyBinding{"not initialized"};
    inline std::atomic<int> effectiveWindow{0},recordCount{0};
    inline std::atomic<int> historyWindow{0},historyTick{-1};
    inline std::atomic<const char*> lastShot{"none"};
    inline std::atomic<int> lastShotTick{-1},lastShotAge{0};
    inline std::atomic<int> newestTick{-1};
    inline std::atomic<std::uint64_t> captures{0},commands{0},aimUpdates{0},rewindShots{0},ghostDraws{0};
    inline std::atomic_bool bindActive{false};
    inline bool capturingKey=false; // present-thread widget state.
    void Publish(bool menuOpen);
    bool Initialize();
    void Capture();
    void Shutdown();
    struct Ghost {std::uint32_t pawn=0xffffffff;LagComp::Record record;};
    struct AimPoint {LagComp::Vec position;bool selected=false;};
    struct HistoryFrame {Config::history_chams_t settings;std::vector<Ghost> ghosts;std::vector<AimPoint> points;std::uint64_t captured=0;};
    std::shared_ptr<const HistoryFrame> ReadHistory();
}
