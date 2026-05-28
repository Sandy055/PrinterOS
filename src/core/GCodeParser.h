#ifndef PRINTEROS_GCODE_PARSER_H
#define PRINTEROS_GCODE_PARSER_H

// =============================================================================
// GCodeParser — Reading 3D Printer Instructions
// =============================================================================
//
// G-code is the universal language for CNC machines and 3D printers.
// Each line is one instruction telling the printer what to do:
//
//   G28           → Home all axes (go to origin)
//   G1 X10 Y20 Z0.2 F1500 → Move to (10,20,0.2) at speed 1500 mm/min
//   G1 X30 Y20 E0.5 → Move to (30,20) while extruding 0.5mm of filament
//   M104 S200     → Set hotend temperature to 200°C
//   M140 S60      → Set bed temperature to 60°C
//   M106 S255     → Turn fan on at full speed
//   G92 E0        → Reset extruder position to 0
//
// The parser reads a .gcode file and converts it into a list of
// structured Command objects that the motion controller can execute.

#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <stdexcept>
#include <algorithm>
#include <cmath>

namespace PrinterOS {

// Types of commands the printer understands
enum class CommandType {
    G0_RAPID_MOVE,      // Fast move (no extrusion)
    G1_LINEAR_MOVE,     // Controlled move (may extrude)
    G28_HOME,           // Home axes
    G92_SET_POSITION,   // Set current position without moving
    M104_SET_HOTEND,    // Set hotend temperature
    M109_WAIT_HOTEND,   // Set hotend temp and wait
    M140_SET_BED,       // Set bed temperature
    M190_WAIT_BED,      // Set bed temp and wait
    M106_FAN_ON,        // Turn fan on
    M107_FAN_OFF,       // Turn fan off
    UNKNOWN
};

// A single parsed command with its parameters
struct Command {
    CommandType type = CommandType::UNKNOWN;
    int lineNumber = 0;          // Line in the .gcode file
    float x = 0, y = 0, z = 0;  // Target position (mm)
    float e = 0;                 // Extruder position (mm)
    float f = 0;                 // Feedrate / speed (mm/min)
    float s = 0;                 // Parameter (temperature, fan speed)
    bool hasX = false, hasY = false, hasZ = false;
    bool hasE = false, hasF = false, hasS = false;

    // Is this a move command?
    bool isMove() const {
        return type == CommandType::G0_RAPID_MOVE ||
               type == CommandType::G1_LINEAR_MOVE;
    }

    // Is this an extrusion move? (depositing material)
    bool isExtrusion() const {
        return type == CommandType::G1_LINEAR_MOVE && hasE && e > 0;
    }
};

// Layer metadata extracted from G-code
struct LayerInfo {
    int startCommand = 0;  // Index of first command in this layer
    int endCommand = 0;    // Index of last command
    float z = 0;           // Layer height
    int moveCount = 0;     // Number of moves in this layer
};


class GCodeParser {
public:
    struct ParseResult {
        std::vector<Command> commands;
        std::vector<LayerInfo> layers;
        float totalDistance = 0;       // Total travel distance (mm)
        float totalExtrusion = 0;      // Total filament used (mm)
        float maxX = 0, maxY = 0, maxZ = 0;
        float minX = 1e9f, minY = 1e9f;
        int moveCount = 0;
        int extrusionCount = 0;
    };

    static ParseResult parse(const std::string& filepath) {
        std::ifstream file(filepath);
        if (!file.is_open()) {
            throw std::runtime_error("Cannot open G-code file: " + filepath);
        }
        return parseStream(file);
    }

    static ParseResult parseString(const std::string& gcode) {
        std::istringstream stream(gcode);
        return parseStream(stream);
    }

private:
    static ParseResult parseStream(std::istream& stream) {
        ParseResult result;
        std::string line;
        int lineNum = 0;
        float lastX = 0, lastY = 0, lastZ = 0;
        float currentZ = -1;

        while (std::getline(stream, line)) {
            lineNum++;

            // Strip comments (everything after ';')
            size_t commentPos = line.find(';');
            if (commentPos != std::string::npos) {
                line = line.substr(0, commentPos);
            }

            // Trim whitespace
            size_t start = line.find_first_not_of(" \t\r\n");
            if (start == std::string::npos) continue;
            line = line.substr(start);
            if (line.empty()) continue;

            Command cmd = parseLine(line, lineNum);
            if (cmd.type == CommandType::UNKNOWN) continue;

            // Track position for distance calculation
            if (cmd.isMove()) {
                float targetX = cmd.hasX ? cmd.x : lastX;
                float targetY = cmd.hasY ? cmd.y : lastY;
                float targetZ = cmd.hasZ ? cmd.z : lastZ;

                float dx = targetX - lastX;
                float dy = targetY - lastY;
                float dz = targetZ - lastZ;
                result.totalDistance += std::sqrt(dx*dx + dy*dy + dz*dz);

                if (cmd.isExtrusion()) {
                    result.totalExtrusion += cmd.e;
                    result.extrusionCount++;
                }

                // Track bounds
                result.maxX = std::max(result.maxX, targetX);
                result.maxY = std::max(result.maxY, targetY);
                result.maxZ = std::max(result.maxZ, targetZ);
                result.minX = std::min(result.minX, targetX);
                result.minY = std::min(result.minY, targetY);

                // Detect layer changes (Z height change)
                if (cmd.hasZ && std::abs(targetZ - currentZ) > 0.001f) {
                    LayerInfo layer;
                    layer.z = targetZ;
                    layer.startCommand = result.commands.size();
                    if (!result.layers.empty()) {
                        result.layers.back().endCommand = result.commands.size() - 1;
                    }
                    result.layers.push_back(layer);
                    currentZ = targetZ;
                }

                lastX = targetX;
                lastY = targetY;
                lastZ = targetZ;
                result.moveCount++;
            }

            result.commands.push_back(cmd);
        }

        // Close the last layer
        if (!result.layers.empty()) {
            result.layers.back().endCommand = result.commands.size() - 1;
            for (auto& layer : result.layers) {
                layer.moveCount = layer.endCommand - layer.startCommand + 1;
            }
        }

        if (result.commands.empty()) {
            throw std::runtime_error("G-code file contains no valid commands");
        }

        return result;
    }

    static Command parseLine(const std::string& line, int lineNum) {
        Command cmd;
        cmd.lineNumber = lineNum;

        std::istringstream iss(line);
        std::string token;
        iss >> token;

        // Convert to uppercase for case-insensitive matching
        std::string upper = token;
        std::transform(upper.begin(), upper.end(), upper.begin(), ::toupper);

        if (upper == "G0") cmd.type = CommandType::G0_RAPID_MOVE;
        else if (upper == "G1") cmd.type = CommandType::G1_LINEAR_MOVE;
        else if (upper == "G28") cmd.type = CommandType::G28_HOME;
        else if (upper == "G92") cmd.type = CommandType::G92_SET_POSITION;
        else if (upper == "M104") cmd.type = CommandType::M104_SET_HOTEND;
        else if (upper == "M109") cmd.type = CommandType::M109_WAIT_HOTEND;
        else if (upper == "M140") cmd.type = CommandType::M140_SET_BED;
        else if (upper == "M190") cmd.type = CommandType::M190_WAIT_BED;
        else if (upper == "M106") cmd.type = CommandType::M106_FAN_ON;
        else if (upper == "M107") cmd.type = CommandType::M107_FAN_OFF;
        else return cmd; // Unknown command

        // Parse parameters (X, Y, Z, E, F, S)
        while (iss >> token) {
            if (token.empty()) continue;
            char param = std::toupper(token[0]);
            float value = 0;
            try {
                value = std::stof(token.substr(1));
            } catch (...) {
                continue;
            }

            switch (param) {
                case 'X': cmd.x = value; cmd.hasX = true; break;
                case 'Y': cmd.y = value; cmd.hasY = true; break;
                case 'Z': cmd.z = value; cmd.hasZ = true; break;
                case 'E': cmd.e = value; cmd.hasE = true; break;
                case 'F': cmd.f = value; cmd.hasF = true; break;
                case 'S': cmd.s = value; cmd.hasS = true; break;
            }
        }

        return cmd;
    }
};

} // namespace PrinterOS

#endif // PRINTEROS_GCODE_PARSER_H
