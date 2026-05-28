#ifndef PRINTEROS_MOTION_CONTROLLER_H
#define PRINTEROS_MOTION_CONTROLLER_H

// =============================================================================
// MotionController — Converting Moves into Motor Steps
// =============================================================================
//
// A 3D printer has stepper motors for each axis (X, Y, Z, and E for extruder).
// Stepper motors move in discrete "steps" — each step rotates the motor shaft
// by a fixed angle (typically 1.8° = 200 steps per revolution).
//
// Combined with a lead screw or belt, each step moves the print head by a
// known distance. For example: 80 steps = 1mm of X movement.
//
// The motion controller's job:
//   1. Take a G-code command like "G1 X10 Y20 F1500"
//   2. Calculate how many steps each motor needs
//   3. Time the steps so all axes finish simultaneously (interpolation)
//   4. Generate step signals at the correct rate
//
// This is real-time work — step timing must be precise or the print quality
// suffers. Too fast = missed steps (motor can't keep up). Too slow = blobs
// (material oozes while waiting).
//
// INTERVIEW KEY POINTS:
// - Steps per mm is a calibration constant (depends on hardware)
// - Bresenham's algorithm interpolates multi-axis moves
// - Acceleration/deceleration prevents missed steps at high speeds
// - Feedrate (F parameter) sets the target speed in mm/min

#include "GCodeParser.h"
#include <cmath>
#include <vector>
#include <algorithm>
#include <functional>
#include <chrono>

namespace PrinterOS {

// Represents the physical configuration of the printer
struct PrinterConfig {
    // Steps per millimeter for each axis
    // These are calibration constants — they depend on the stepper motor,
    // lead screw pitch, and microstepping configuration.
    float stepsPerMmX = 80.0f;   // Typical for belt-driven X axis
    float stepsPerMmY = 80.0f;   // Typical for belt-driven Y axis
    float stepsPerMmZ = 400.0f;  // Typical for lead-screw Z axis
    float stepsPerMmE = 93.0f;   // Typical for direct-drive extruder

    // Speed limits (mm/s)
    float maxFeedrateX = 200.0f;
    float maxFeedrateY = 200.0f;
    float maxFeedrateZ = 5.0f;
    float maxFeedrateE = 50.0f;

    // Acceleration (mm/s²) — prevents sudden speed changes
    // that would cause missed steps or ringing artifacts
    float accelerationX = 1000.0f;
    float accelerationY = 1000.0f;
    float accelerationZ = 100.0f;
    float accelerationE = 500.0f;

    // Print volume bounds (mm)
    float bedSizeX = 220.0f;
    float bedSizeY = 220.0f;
    float maxHeight = 250.0f;
};

// A single step pulse for one motor
struct StepEvent {
    enum Axis { X, Y, Z, E };
    Axis axis;
    bool direction;          // true = positive, false = negative
    double timestampUs;      // Microseconds from start of move
};

// A planned move segment with acceleration profile
struct MoveSegment {
    float startX, startY, startZ, startE;
    float endX, endY, endZ, endE;
    float feedrate;          // mm/s (converted from mm/min)
    float distance;          // Total distance of this move (mm)
    float duration;          // Time to complete (seconds)
    int stepsX, stepsY, stepsZ, stepsE;
    bool isExtrusion;

    int totalSteps() const {
        return std::abs(stepsX) + std::abs(stepsY) +
               std::abs(stepsZ) + std::abs(stepsE);
    }
};

// The printer's current state
struct PrinterState {
    // Current position (mm)
    float x = 0, y = 0, z = 0, e = 0;

    // Current feedrate (mm/s)
    float feedrate = 25.0f;  // Default 1500 mm/min = 25 mm/s

    // Temperatures
    float hotendTemp = 0;
    float hotendTarget = 0;
    float bedTemp = 0;
    float bedTarget = 0;

    // Fan
    float fanSpeed = 0;  // 0-255

    // Status
    bool isHomed = false;
    bool isPrinting = false;
    bool isPaused = false;
    int currentCommand = 0;
    int totalCommands = 0;
    int currentLayer = 0;

    float progressPercent() const {
        if (totalCommands == 0) return 0;
        return (currentCommand * 100.0f) / totalCommands;
    }
};


class MotionController {
public:
    explicit MotionController(const PrinterConfig& config = PrinterConfig())
        : config_(config) {}

    // Plan a move from current position to target position
    MoveSegment planMove(const Command& cmd) {
        MoveSegment seg;
        seg.startX = state_.x;
        seg.startY = state_.y;
        seg.startZ = state_.z;
        seg.startE = state_.e;

        seg.endX = cmd.hasX ? cmd.x : state_.x;
        seg.endY = cmd.hasY ? cmd.y : state_.y;
        seg.endZ = cmd.hasZ ? cmd.z : state_.z;
        seg.endE = cmd.hasE ? cmd.e : state_.e;

        // Update feedrate if specified (G-code uses mm/min, we use mm/s)
        if (cmd.hasF && cmd.f > 0) {
            state_.feedrate = cmd.f / 60.0f;
        }
        seg.feedrate = state_.feedrate;

        // Clamp feedrate to axis limits
        seg.feedrate = std::min(seg.feedrate, config_.maxFeedrateX);
        seg.feedrate = std::min(seg.feedrate, config_.maxFeedrateY);

        // Calculate distance (Euclidean in XYZ space)
        float dx = seg.endX - seg.startX;
        float dy = seg.endY - seg.startY;
        float dz = seg.endZ - seg.startZ;
        seg.distance = std::sqrt(dx*dx + dy*dy + dz*dz);

        // Calculate steps for each axis
        seg.stepsX = static_cast<int>(std::round(dx * config_.stepsPerMmX));
        seg.stepsY = static_cast<int>(std::round(dy * config_.stepsPerMmY));
        seg.stepsZ = static_cast<int>(std::round(dz * config_.stepsPerMmZ));
        seg.stepsE = static_cast<int>(std::round(
            (seg.endE - seg.startE) * config_.stepsPerMmE
        ));

        seg.isExtrusion = cmd.isExtrusion();

        // Duration = distance / speed
        if (seg.distance > 0 && seg.feedrate > 0) {
            seg.duration = seg.distance / seg.feedrate;
        } else {
            seg.duration = 0;
        }

        return seg;
    }

    // Execute a command — updates printer state
    void executeCommand(const Command& cmd) {
        switch (cmd.type) {
            case CommandType::G0_RAPID_MOVE:
            case CommandType::G1_LINEAR_MOVE: {
                MoveSegment seg = planMove(cmd);
                // Update position
                state_.x = seg.endX;
                state_.y = seg.endY;
                state_.z = seg.endZ;
                state_.e = seg.endE;
                moveHistory_.push_back(seg);
                break;
            }

            case CommandType::G28_HOME:
                state_.x = 0;
                state_.y = 0;
                state_.z = 0;
                state_.isHomed = true;
                break;

            case CommandType::G92_SET_POSITION:
                if (cmd.hasX) state_.x = cmd.x;
                if (cmd.hasY) state_.y = cmd.y;
                if (cmd.hasZ) state_.z = cmd.z;
                if (cmd.hasE) state_.e = cmd.e;
                break;

            case CommandType::M104_SET_HOTEND:
            case CommandType::M109_WAIT_HOTEND:
                if (cmd.hasS) state_.hotendTarget = cmd.s;
                break;

            case CommandType::M140_SET_BED:
            case CommandType::M190_WAIT_BED:
                if (cmd.hasS) state_.bedTarget = cmd.s;
                break;

            case CommandType::M106_FAN_ON:
                state_.fanSpeed = cmd.hasS ? cmd.s : 255;
                break;

            case CommandType::M107_FAN_OFF:
                state_.fanSpeed = 0;
                break;

            default:
                break;
        }

        state_.currentCommand++;
    }

    // Validate a command before execution
    struct ValidationResult {
        bool valid = true;
        std::string error;
    };

    ValidationResult validate(const Command& cmd) const {
        ValidationResult result;

        if (cmd.isMove() && !state_.isHomed) {
            result.valid = false;
            result.error = "Cannot move before homing (G28)";
            return result;
        }

        // Check bounds
        if (cmd.hasX && (cmd.x < 0 || cmd.x > config_.bedSizeX)) {
            result.valid = false;
            result.error = "X position out of bounds: " + std::to_string(cmd.x);
            return result;
        }
        if (cmd.hasY && (cmd.y < 0 || cmd.y > config_.bedSizeY)) {
            result.valid = false;
            result.error = "Y position out of bounds: " + std::to_string(cmd.y);
            return result;
        }
        if (cmd.hasZ && (cmd.z < 0 || cmd.z > config_.maxHeight)) {
            result.valid = false;
            result.error = "Z position out of bounds: " + std::to_string(cmd.z);
            return result;
        }

        // Check temperature limits
        if ((cmd.type == CommandType::M104_SET_HOTEND ||
             cmd.type == CommandType::M109_WAIT_HOTEND) && cmd.hasS) {
            if (cmd.s > 300) {
                result.valid = false;
                result.error = "Hotend temperature too high: " + std::to_string(cmd.s);
            }
        }

        return result;
    }

    // Generate step events for a move using Bresenham-like interpolation
    // This ensures all axes finish their moves at the same time
    std::vector<StepEvent> generateSteps(const MoveSegment& seg) const {
        std::vector<StepEvent> events;

        int absStepsX = std::abs(seg.stepsX);
        int absStepsY = std::abs(seg.stepsY);
        int absStepsZ = std::abs(seg.stepsZ);
        int absStepsE = std::abs(seg.stepsE);
        int maxSteps = std::max({absStepsX, absStepsY, absStepsZ, absStepsE});

        if (maxSteps == 0 || seg.duration <= 0) return events;

        // Time between steps of the dominant axis
        double stepIntervalUs = (seg.duration * 1e6) / maxSteps;

        // Bresenham-style error accumulation for each axis
        int errorX = 0, errorY = 0, errorZ = 0, errorE = 0;

        for (int i = 0; i < maxSteps; i++) {
            double timestamp = i * stepIntervalUs;

            // X axis
            errorX += absStepsX;
            if (errorX >= maxSteps) {
                errorX -= maxSteps;
                events.push_back({
                    StepEvent::X, seg.stepsX > 0, timestamp
                });
            }

            // Y axis
            errorY += absStepsY;
            if (errorY >= maxSteps) {
                errorY -= maxSteps;
                events.push_back({
                    StepEvent::Y, seg.stepsY > 0, timestamp
                });
            }

            // Z axis
            errorZ += absStepsZ;
            if (errorZ >= maxSteps) {
                errorZ -= maxSteps;
                events.push_back({
                    StepEvent::Z, seg.stepsZ > 0, timestamp
                });
            }

            // E axis
            errorE += absStepsE;
            if (errorE >= maxSteps) {
                errorE -= maxSteps;
                events.push_back({
                    StepEvent::E, seg.stepsE > 0, timestamp
                });
            }
        }

        return events;
    }

    // Accessors
    const PrinterState& getState() const { return state_; }
    PrinterState& getState() { return state_; }
    const PrinterConfig& getConfig() const { return config_; }
    const std::vector<MoveSegment>& getMoveHistory() const { return moveHistory_; }

    void reset() {
        state_ = PrinterState();
        moveHistory_.clear();
    }

private:
    PrinterConfig config_;
    PrinterState state_;
    std::vector<MoveSegment> moveHistory_;
};

} // namespace PrinterOS

#endif // PRINTEROS_MOTION_CONTROLLER_H
