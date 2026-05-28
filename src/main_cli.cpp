// =============================================================================
// PrinterOS CLI — Command Line Printer Controller
// =============================================================================
// Usage: ./printeros <file.gcode> [--validate] [--stats]

#include "core/GCodeParser.h"
#include "core/MotionController.h"
#include "core/PrintEngine.h"
#include "core/SerialProtocol.h"

#include <iostream>
#include <string>

using namespace PrinterOS;

int main(int argc, char* argv[]) {
    std::cout << "╔═══════════════════════════════════════╗\n";
    std::cout << "║  PrinterOS — Embedded Printer Control  ║\n";
    std::cout << "╚═══════════════════════════════════════╝\n\n";

    if (argc < 2) {
        std::cerr << "Usage: " << argv[0] << " <file.gcode> [--validate] [--stats]\n";
        return 1;
    }

    std::string inputFile = argv[1];
    bool validateOnly = false;
    bool showStats = false;

    for (int i = 2; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--validate") validateOnly = true;
        if (arg == "--stats") showStats = true;
    }

    try {
        // ── Parse G-code ──
        std::cout << "Loading: " << inputFile << "\n";
        auto result = GCodeParser::parse(inputFile);
        std::cout << "  Commands: " << result.commands.size() << "\n";
        std::cout << "  Layers: " << result.layers.size() << "\n";
        std::cout << "  Moves: " << result.moveCount << "\n";
        std::cout << "  Extrusions: " << result.extrusionCount << "\n";
        std::cout << "  Total distance: " << result.totalDistance << " mm\n";
        std::cout << "  Total filament: " << result.totalExtrusion << " mm\n";
        std::cout << "  Print area: [" << result.minX << ", " << result.minY
                  << "] to [" << result.maxX << ", " << result.maxY << "]\n";
        std::cout << "  Max height: " << result.maxZ << " mm\n\n";

        // ── Validate ──
        if (validateOnly) {
            std::cout << "Validating commands...\n";
            MotionController controller;
            int warnings = 0;
            for (const auto& cmd : result.commands) {
                if (cmd.type == CommandType::G28_HOME) {
                    controller.executeCommand(cmd);
                    continue;
                }
                auto v = controller.validate(cmd);
                if (!v.valid) {
                    std::cout << "  Line " << cmd.lineNumber << ": " << v.error << "\n";
                    warnings++;
                }
                controller.executeCommand(cmd);
            }
            std::cout << "  Warnings: " << warnings << "\n\n";
        }

        // ── Simulate Print ──
        if (!validateOnly) {
            std::cout << "Simulating print...\n";
            PrintEngine engine;
            engine.onLog([](const std::string& msg) {
                std::cout << "  [LOG] " << msg << "\n";
            });

            engine.loadJob(inputFile);
            engine.runBlocking();

            const auto& state = engine.getState();
            std::cout << "\n  Final position: (" << state.x << ", "
                      << state.y << ", " << state.z << ")\n";
            std::cout << "  Commands executed: " << state.currentCommand << "\n";
            std::cout << "  Layers completed: " << state.currentLayer << "\n";

            // ── Serial protocol demo ──
            std::cout << "\nSerial protocol demo:\n";
            auto exchange = SerialProtocol::simulateExchange("G1 X10 Y20 F1500", 1);
            std::cout << "  Sent: " << exchange.sent.framed;
            std::cout << "  Response: " << exchange.response.raw;
            std::cout << "  Checksum valid: "
                      << (SerialProtocol::validateChecksum(exchange.sent.framed) ? "yes" : "no")
                      << "\n";
        }

        // ── Stats ──
        if (showStats) {
            std::cout << "\nMove statistics:\n";
            MotionController controller;
            int totalSteps = 0;
            for (const auto& cmd : result.commands) {
                if (cmd.isMove()) {
                    auto seg = controller.planMove(cmd);
                    totalSteps += seg.totalSteps();
                }
                controller.executeCommand(cmd);
            }
            std::cout << "  Total step events: " << totalSteps << "\n";
        }

        std::cout << "\nDone!\n";

    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }

    return 0;
}
