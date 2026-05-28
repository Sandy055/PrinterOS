#ifndef PRINTEROS_PRINT_ENGINE_H
#define PRINTEROS_PRINT_ENGINE_H

// =============================================================================
// PrintEngine — Multithreaded Print Job Orchestrator
// =============================================================================
//
// This is the top-level controller that runs a print job. It manages:
//   1. A command execution thread (processes G-code commands)
//   2. A temperature monitoring thread (simulates thermal control)
//   3. Signal handling for pause/resume/abort (POSIX signals)
//
// ARCHITECTURE:
//   Main Thread → loads G-code, starts print
//   Worker Thread 1 → executes commands sequentially
//   Worker Thread 2 → monitors temperatures, reports status
//   Signal Handler → catches SIGUSR1 (pause), SIGUSR2 (resume), SIGINT (abort)
//
// Thread synchronization uses:
//   - std::mutex to protect shared printer state
//   - std::condition_variable to pause/resume the command thread
//   - std::atomic<bool> for lock-free status flags
//
// INTERVIEW KEY POINTS:
// - POSIX signals are asynchronous — they interrupt any thread at any time
// - Signal handlers must be async-signal-safe (no malloc, no printf)
// - We use sig_atomic_t for the signal flag (guaranteed atomic on signal delivery)
// - The actual pause logic happens in the worker thread, not the signal handler
//   (handler just sets a flag, thread checks it)

#include "MotionController.h"
#include "GCodeParser.h"
#include "SerialProtocol.h"

#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <functional>
#include <csignal>
#include <chrono>
#include <iostream>

namespace PrinterOS {

// Global signal flags — must be sig_atomic_t for async-signal safety
// These are global because signal handlers can't access class members
namespace SignalFlags {
    static volatile sig_atomic_t pauseRequested = 0;
    static volatile sig_atomic_t resumeRequested = 0;
    static volatile sig_atomic_t abortRequested = 0;
}

// Signal handlers — keep these minimal (async-signal-safe only)
inline void handlePauseSignal(int) {
    SignalFlags::pauseRequested = 1;
}
inline void handleResumeSignal(int) {
    SignalFlags::resumeRequested = 1;
}
inline void handleAbortSignal(int) {
    SignalFlags::abortRequested = 1;
}


class PrintEngine {
public:
    // Callback types for status updates
    using StatusCallback = std::function<void(const PrinterState&)>;
    using LogCallback = std::function<void(const std::string&)>;

    explicit PrintEngine(const PrinterConfig& config = PrinterConfig())
        : controller_(config), running_(false), paused_(false) {}

    ~PrintEngine() {
        abort();
    }

    // Install POSIX signal handlers
    void installSignalHandlers() {
        std::signal(SIGUSR1, handlePauseSignal);
        std::signal(SIGUSR2, handleResumeSignal);
        std::signal(SIGINT, handleAbortSignal);
    }

    // Load a G-code file for printing
    bool loadJob(const std::string& filepath) {
        try {
            parseResult_ = GCodeParser::parse(filepath);
            controller_.reset();
            controller_.getState().totalCommands = parseResult_.commands.size();
            log("Loaded " + std::to_string(parseResult_.commands.size()) +
                " commands, " + std::to_string(parseResult_.layers.size()) +
                " layers");
            return true;
        } catch (const std::exception& e) {
            log("Load error: " + std::string(e.what()));
            return false;
        }
    }

    // Load from string (for testing)
    bool loadJobFromString(const std::string& gcode) {
        try {
            parseResult_ = GCodeParser::parseString(gcode);
            controller_.reset();
            controller_.getState().totalCommands = parseResult_.commands.size();
            return true;
        } catch (...) {
            return false;
        }
    }

    // Start the print job (launches worker threads)
    void start() {
        if (running_) return;
        running_ = true;
        paused_ = false;

        // Reset signal flags
        SignalFlags::pauseRequested = 0;
        SignalFlags::resumeRequested = 0;
        SignalFlags::abortRequested = 0;

        controller_.getState().isPrinting = true;

        // Launch command execution thread
        commandThread_ = std::thread([this] { commandLoop(); });

        // Launch temperature monitoring thread
        monitorThread_ = std::thread([this] { monitorLoop(); });

        log("Print started");
    }

    // Pause the print (thread-safe)
    void pause() {
        std::unique_lock<std::mutex> lock(mutex_);
        paused_ = true;
        controller_.getState().isPaused = true;
        log("Print paused");
    }

    // Resume the print (thread-safe)
    void resume() {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            paused_ = false;
            controller_.getState().isPaused = false;
        }
        pauseCondition_.notify_one();
        log("Print resumed");
    }

    // Abort the print
    void abort() {
        running_ = false;
        paused_ = false;
        pauseCondition_.notify_all();

        if (commandThread_.joinable()) commandThread_.join();
        if (monitorThread_.joinable()) monitorThread_.join();

        controller_.getState().isPrinting = false;
        controller_.getState().isPaused = false;
    }

    // Run the print synchronously (blocking — for CLI use)
    void runBlocking() {
        if (parseResult_.commands.empty()) {
            throw std::runtime_error("No G-code loaded");
        }

        controller_.getState().isPrinting = true;
        controller_.getState().totalCommands = parseResult_.commands.size();

        for (size_t i = 0; i < parseResult_.commands.size(); i++) {
            const auto& cmd = parseResult_.commands[i];

            auto validation = controller_.validate(cmd);
            if (!validation.valid) {
                log("Warning line " + std::to_string(cmd.lineNumber) +
                    ": " + validation.error);
                continue;
            }

            controller_.executeCommand(cmd);

            // Track layer changes
            for (size_t l = 0; l < parseResult_.layers.size(); l++) {
                if (static_cast<int>(i) >= parseResult_.layers[l].startCommand &&
                    static_cast<int>(i) <= parseResult_.layers[l].endCommand) {
                    controller_.getState().currentLayer = l;
                    break;
                }
            }
        }

        controller_.getState().isPrinting = false;
    }

    // Set callbacks
    void onStatusUpdate(StatusCallback cb) { statusCallback_ = cb; }
    void onLog(LogCallback cb) { logCallback_ = cb; }

    // Accessors
    const PrinterState& getState() const { return controller_.getState(); }
    const MotionController& getController() const { return controller_; }
    const GCodeParser::ParseResult& getParseResult() const { return parseResult_; }
    bool isRunning() const { return running_; }
    bool isPaused() const { return paused_; }

private:
    // Command execution loop — runs in its own thread
    void commandLoop() {
        for (size_t i = 0; i < parseResult_.commands.size() && running_; i++) {
            // Check for POSIX signal flags
            if (SignalFlags::pauseRequested) {
                SignalFlags::pauseRequested = 0;
                pause();
            }
            if (SignalFlags::resumeRequested) {
                SignalFlags::resumeRequested = 0;
                resume();
            }
            if (SignalFlags::abortRequested) {
                SignalFlags::abortRequested = 0;
                log("Abort signal received");
                running_ = false;
                break;
            }

            // Wait if paused
            {
                std::unique_lock<std::mutex> lock(mutex_);
                pauseCondition_.wait(lock, [this] {
                    return !paused_ || !running_;
                });
            }

            if (!running_) break;

            const auto& cmd = parseResult_.commands[i];

            // Validate before executing
            auto validation = controller_.validate(cmd);
            if (!validation.valid) {
                log("Skip line " + std::to_string(cmd.lineNumber) +
                    ": " + validation.error);
                continue;
            }

            // Execute
            {
                std::lock_guard<std::mutex> lock(mutex_);
                controller_.executeCommand(cmd);
            }

            // Track layer
            for (size_t l = 0; l < parseResult_.layers.size(); l++) {
                if (static_cast<int>(i) >= parseResult_.layers[l].startCommand &&
                    static_cast<int>(i) <= parseResult_.layers[l].endCommand) {
                    controller_.getState().currentLayer = l;
                    break;
                }
            }

            // Simulate real-time execution delay (proportional to move duration)
            if (cmd.isMove()) {
                auto seg = controller_.planMove(cmd);
                if (seg.duration > 0) {
                    // Scale down for simulation (1000x faster than real-time)
                    auto sleepUs = static_cast<int>(seg.duration * 1000);
                    std::this_thread::sleep_for(std::chrono::microseconds(sleepUs));
                }
            }
        }

        running_ = false;
        controller_.getState().isPrinting = false;
        log("Print complete");
    }

    // Temperature monitoring loop — runs in its own thread
    void monitorLoop() {
        while (running_) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                // Simulate temperature approaching target
                auto& state = controller_.getState();
                if (state.hotendTarget > 0) {
                    float diff = state.hotendTarget - state.hotendTemp;
                    state.hotendTemp += diff * 0.05f; // Exponential approach
                }
                if (state.bedTarget > 0) {
                    float diff = state.bedTarget - state.bedTemp;
                    state.bedTemp += diff * 0.03f;
                }
            }

            // Report status via callback
            if (statusCallback_) {
                statusCallback_(controller_.getState());
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    void log(const std::string& msg) {
        if (logCallback_) {
            logCallback_(msg);
        }
    }

    MotionController controller_;
    GCodeParser::ParseResult parseResult_;

    std::thread commandThread_;
    std::thread monitorThread_;
    std::mutex mutex_;
    std::condition_variable pauseCondition_;

    std::atomic<bool> running_;
    std::atomic<bool> paused_;

    StatusCallback statusCallback_;
    LogCallback logCallback_;
};

} // namespace PrinterOS

#endif // PRINTEROS_PRINT_ENGINE_H
