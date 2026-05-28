// =============================================================================
// PrinterOS Unit Tests
// =============================================================================

#include "../src/core/GCodeParser.h"
#include "../src/core/MotionController.h"
#include "../src/core/PrintEngine.h"
#include "../src/core/SerialProtocol.h"

#include <iostream>
#include <cassert>
#include <cmath>

using namespace PrinterOS;

static int testsPassed = 0;
static int testsFailed = 0;

#define TEST(name) \
    void name(); \
    struct name##_reg { \
        name##_reg() { \
            std::cout << "  Running " << #name << "... "; \
            try { name(); std::cout << "PASSED\n"; testsPassed++; } \
            catch (const std::exception& e) { std::cout << "FAILED: " << e.what() << "\n"; testsFailed++; } \
        } \
    } name##_inst; \
    void name()

#define ASSERT_TRUE(x) if (!(x)) throw std::runtime_error("Assert failed: " #x)
#define ASSERT_EQ(a,b) if ((a)!=(b)) throw std::runtime_error("Assert EQ failed: " + std::to_string(a) + " vs " + std::to_string(b))
#define ASSERT_NEAR(a,b,e) if (std::fabs((a)-(b))>(e)) throw std::runtime_error("Assert NEAR failed: " + std::to_string(a) + " vs " + std::to_string(b))

// ═══ G-CODE PARSER TESTS ═══

TEST(test_parse_basic_gcode) {
    auto result = GCodeParser::parseString(
        "G28\nG1 X10 Y20 Z0.2 F1500\nG1 X30 Y20 E0.5\n"
    );
    ASSERT_TRUE(result.commands.size() == 3);
    ASSERT_TRUE(result.commands[0].type == CommandType::G28_HOME);
    ASSERT_TRUE(result.commands[1].type == CommandType::G1_LINEAR_MOVE);
    ASSERT_NEAR(result.commands[1].x, 10.0f, 0.01f);
    ASSERT_NEAR(result.commands[1].y, 20.0f, 0.01f);
}

TEST(test_parse_comments_stripped) {
    auto result = GCodeParser::parseString(
        "; This is a comment\nG28 ; Home axes\nG1 X10\n"
    );
    ASSERT_EQ(result.commands.size(), (size_t)2);
}

TEST(test_parse_temperature_commands) {
    auto result = GCodeParser::parseString(
        "M104 S200\nM140 S60\nM106 S255\n"
    );
    ASSERT_EQ(result.commands.size(), (size_t)3);
    ASSERT_TRUE(result.commands[0].type == CommandType::M104_SET_HOTEND);
    ASSERT_NEAR(result.commands[0].s, 200.0f, 0.01f);
}

TEST(test_parse_layer_detection) {
    auto result = GCodeParser::parseString(
        "G28\nG1 Z0.2 F600\nG1 X10 Y10\nG1 X20\nG1 Z0.4\nG1 X10\n"
    );
    ASSERT_TRUE(result.layers.size() >= 2);
}

TEST(test_parse_empty_throws) {
    bool threw = false;
    try { GCodeParser::parseString(""); }
    catch (...) { threw = true; }
    ASSERT_TRUE(threw);
}

TEST(test_parse_distance_calculation) {
    auto result = GCodeParser::parseString("G28\nG1 X10 Y0 F1500\n");
    ASSERT_NEAR(result.totalDistance, 10.0f, 0.1f);
}


// ═══ MOTION CONTROLLER TESTS ═══

TEST(test_motion_plan_move) {
    MotionController mc;
    mc.getState().isHomed = true;

    Command cmd;
    cmd.type = CommandType::G1_LINEAR_MOVE;
    cmd.x = 10; cmd.hasX = true;
    cmd.y = 0; cmd.hasY = true;
    cmd.f = 1500; cmd.hasF = true;

    auto seg = mc.planMove(cmd);
    ASSERT_EQ(seg.stepsX, 800);  // 10mm * 80 steps/mm
    ASSERT_EQ(seg.stepsY, 0);
    ASSERT_NEAR(seg.distance, 10.0f, 0.01f);
}

TEST(test_motion_steps_per_mm) {
    PrinterConfig config;
    config.stepsPerMmX = 80;
    MotionController mc(config);
    mc.getState().isHomed = true;

    Command cmd;
    cmd.type = CommandType::G1_LINEAR_MOVE;
    cmd.x = 5; cmd.hasX = true;
    cmd.f = 1500; cmd.hasF = true;

    auto seg = mc.planMove(cmd);
    ASSERT_EQ(seg.stepsX, 400); // 5mm * 80 = 400 steps
}

TEST(test_motion_validate_bounds) {
    MotionController mc;
    mc.getState().isHomed = true;

    Command cmd;
    cmd.type = CommandType::G1_LINEAR_MOVE;
    cmd.x = 999; cmd.hasX = true; // Way out of bounds

    auto v = mc.validate(cmd);
    ASSERT_TRUE(!v.valid);
}

TEST(test_motion_validate_not_homed) {
    MotionController mc; // Not homed

    Command cmd;
    cmd.type = CommandType::G1_LINEAR_MOVE;
    cmd.x = 10; cmd.hasX = true;

    auto v = mc.validate(cmd);
    ASSERT_TRUE(!v.valid);
}

TEST(test_motion_home_command) {
    MotionController mc;
    Command home;
    home.type = CommandType::G28_HOME;
    mc.executeCommand(home);

    ASSERT_TRUE(mc.getState().isHomed);
    ASSERT_NEAR(mc.getState().x, 0.0f, 0.01f);
    ASSERT_NEAR(mc.getState().y, 0.0f, 0.01f);
}

TEST(test_motion_set_position) {
    MotionController mc;
    Command cmd;
    cmd.type = CommandType::G92_SET_POSITION;
    cmd.e = 0; cmd.hasE = true;
    mc.executeCommand(cmd);
    ASSERT_NEAR(mc.getState().e, 0.0f, 0.01f);
}

TEST(test_motion_generate_steps) {
    MotionController mc;
    mc.getState().isHomed = true;

    Command cmd;
    cmd.type = CommandType::G1_LINEAR_MOVE;
    cmd.x = 1; cmd.hasX = true;
    cmd.f = 1500; cmd.hasF = true;

    auto seg = mc.planMove(cmd);
    auto steps = mc.generateSteps(seg);
    ASSERT_TRUE(steps.size() > 0);
    // 1mm * 80 steps/mm = 80 steps on X axis
    int xSteps = 0;
    for (const auto& s : steps) {
        if (s.axis == StepEvent::X) xSteps++;
    }
    ASSERT_EQ(xSteps, 80);
}

TEST(test_motion_temperature_commands) {
    MotionController mc;
    Command cmd;
    cmd.type = CommandType::M104_SET_HOTEND;
    cmd.s = 200; cmd.hasS = true;
    mc.executeCommand(cmd);
    ASSERT_NEAR(mc.getState().hotendTarget, 200.0f, 0.01f);
}


// ═══ SERIAL PROTOCOL TESTS ═══

TEST(test_serial_frame_command) {
    auto frame = SerialProtocol::frameCommand("G1 X10 Y20", 42);
    ASSERT_TRUE(frame.framed.find("N42") != std::string::npos);
    ASSERT_TRUE(frame.framed.find("*") != std::string::npos);
    ASSERT_TRUE(frame.framed.back() == '\n');
}

TEST(test_serial_checksum_valid) {
    auto frame = SerialProtocol::frameCommand("G28", 1);
    ASSERT_TRUE(SerialProtocol::validateChecksum(frame.framed));
}

TEST(test_serial_checksum_invalid) {
    auto frame = SerialProtocol::frameCommand("G28", 1);
    std::string corrupted = frame.framed;
    corrupted[3] = 'X'; // Corrupt a character
    ASSERT_TRUE(!SerialProtocol::validateChecksum(corrupted));
}

TEST(test_serial_parse_ok) {
    auto resp = SerialProtocol::parseResponse("ok\n");
    ASSERT_TRUE(resp.type == SerialResponse::OK);
}

TEST(test_serial_parse_error) {
    auto resp = SerialProtocol::parseResponse("error: overheating\n");
    ASSERT_TRUE(resp.type == SerialResponse::ERROR);
    ASSERT_TRUE(resp.message == "overheating");
}

TEST(test_serial_parse_temperature) {
    auto resp = SerialProtocol::parseResponse("T:200.0/200.0 B:60.0/60.0\n");
    ASSERT_TRUE(resp.type == SerialResponse::TEMPERATURE);
    ASSERT_NEAR(resp.hotendTemp, 200.0f, 0.1f);
    ASSERT_NEAR(resp.bedTarget, 60.0f, 0.1f);
}

TEST(test_serial_exchange) {
    auto result = SerialProtocol::simulateExchange("G1 X10", 5, "ok\n");
    ASSERT_TRUE(result.success);
    ASSERT_TRUE(result.sent.framed.find("N5") != std::string::npos);
}


// ═══ PRINT ENGINE TESTS ═══

TEST(test_engine_load_and_run) {
    PrintEngine engine;
    bool loaded = engine.loadJobFromString(
        "G28\nG1 X10 Y10 Z0.2 F1500\nG1 X20 Y10 E0.5\n"
    );
    ASSERT_TRUE(loaded);
    engine.runBlocking();
    ASSERT_NEAR(engine.getState().x, 20.0f, 0.01f);
}

TEST(test_engine_state_tracking) {
    PrintEngine engine;
    engine.loadJobFromString(
        "G28\nM104 S200\nG1 X10 F1500\n"
    );
    engine.runBlocking();
    ASSERT_NEAR(engine.getState().hotendTarget, 200.0f, 0.01f);
    ASSERT_TRUE(engine.getState().currentCommand == 3);
}

TEST(test_engine_empty_throws) {
    PrintEngine engine;
    bool threw = false;
    try { engine.runBlocking(); }
    catch (...) { threw = true; }
    ASSERT_TRUE(threw);
}


// ═══ MAIN ═══

int main() {
    std::cout << "\n╔══════════════════════════════════════╗\n";
    std::cout << "║  PrinterOS Test Suite                ║\n";
    std::cout << "╚══════════════════════════════════════╝\n\n";

    std::cout << "\n──────────────────────────────────────\n";
    std::cout << "Results: " << testsPassed << " passed, "
              << testsFailed << " failed\n";

    return testsFailed > 0 ? 1 : 0;
}
