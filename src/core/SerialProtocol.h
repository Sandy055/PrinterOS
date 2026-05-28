#ifndef PRINTEROS_SERIAL_PROTOCOL_H
#define PRINTEROS_SERIAL_PROTOCOL_H

// =============================================================================
// SerialProtocol — Host-to-Printer Communication
// =============================================================================
//
// In a real 3D printer setup, the host computer (running our software)
// sends commands to the printer's microcontroller over a serial connection
// (USB, which appears as a virtual serial port).
//
// The protocol is simple and text-based (like HTTP but simpler):
//
// Host sends:    "G1 X10 Y20 F1500\n"
// Printer replies: "ok\n"              (command accepted)
//                  "error: msg\n"       (command rejected)
//                  "busy\n"             (buffer full, retry later)
//
// We also support status queries:
//   Host sends:    "M105\n"            (query temperatures)
//   Printer replies: "T:200.0/200.0 B:60.0/60.0\n"
//
// This class handles:
//   - Framing: adding newlines, parsing responses
//   - Flow control: waiting for "ok" before sending next command
//   - Checksumming: optional CRC for error detection
//   - Buffering: printer has a small command buffer (~16 commands)
//
// INTERVIEW KEY POINTS:
// - Serial communication is asynchronous — you send a command and wait
// - Flow control prevents buffer overflow on the microcontroller
// - Checksums detect transmission errors (bit flips, noise)
// - The protocol is line-based with \n termination

#include <string>
#include <vector>
#include <queue>
#include <mutex>
#include <functional>
#include <sstream>
#include <cstdint>

namespace PrinterOS {

// Response from the printer
struct SerialResponse {
    enum Type { OK, ERROR, BUSY, TEMPERATURE, POSITION, UNKNOWN };
    Type type = UNKNOWN;
    std::string raw;
    std::string message;

    // Parsed temperature data (from M105 response)
    float hotendTemp = 0, hotendTarget = 0;
    float bedTemp = 0, bedTarget = 0;
};

// A framed command ready to send
struct SerialFrame {
    std::string command;      // Original G-code command
    std::string framed;       // With line number and checksum
    int lineNumber = 0;
    uint8_t checksum = 0;
    bool requiresOk = true;   // Most commands need "ok" response
};


class SerialProtocol {
public:
    // Frame a command for transmission
    // Adds line number and XOR checksum for error detection
    //
    // Input:  "G1 X10 Y20"
    // Output: "N42 G1 X10 Y20*83\n"
    //
    // N42 = line number (for resend requests)
    // *83 = XOR checksum of all characters before the asterisk
    static SerialFrame frameCommand(const std::string& cmd, int lineNumber) {
        SerialFrame frame;
        frame.command = cmd;
        frame.lineNumber = lineNumber;

        // Build the numbered command
        std::string numbered = "N" + std::to_string(lineNumber) + " " + cmd;

        // Calculate XOR checksum
        uint8_t checksum = 0;
        for (char c : numbered) {
            checksum ^= static_cast<uint8_t>(c);
        }
        frame.checksum = checksum;

        // Final framed command with checksum
        frame.framed = numbered + "*" + std::to_string(checksum) + "\n";

        return frame;
    }

    // Parse a response from the printer
    static SerialResponse parseResponse(const std::string& raw) {
        SerialResponse resp;
        resp.raw = raw;

        // Trim whitespace
        std::string line = raw;
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
            line.pop_back();
        }

        if (line == "ok" || line.substr(0, 2) == "ok") {
            resp.type = SerialResponse::OK;
            resp.message = "ok";
        }
        else if (line.substr(0, 5) == "error" || line.substr(0, 5) == "Error") {
            resp.type = SerialResponse::ERROR;
            size_t colonPos = line.find(':');
            if (colonPos != std::string::npos) {
                resp.message = line.substr(colonPos + 1);
                // Trim leading space
                if (!resp.message.empty() && resp.message[0] == ' ') {
                    resp.message = resp.message.substr(1);
                }
            }
        }
        else if (line == "busy") {
            resp.type = SerialResponse::BUSY;
            resp.message = "Printer buffer full";
        }
        else if (line.find("T:") != std::string::npos) {
            resp.type = SerialResponse::TEMPERATURE;
            parseTemperature(line, resp);
        }
        else if (line.find("X:") != std::string::npos) {
            resp.type = SerialResponse::POSITION;
            resp.message = line;
        }
        else {
            resp.type = SerialResponse::UNKNOWN;
            resp.message = line;
        }

        return resp;
    }

    // Validate a checksum on a received frame
    // Returns true if the checksum matches
    static bool validateChecksum(const std::string& frame) {
        size_t starPos = frame.find('*');
        if (starPos == std::string::npos) return false;

        // Calculate checksum of everything before the asterisk
        uint8_t computed = 0;
        for (size_t i = 0; i < starPos; i++) {
            computed ^= static_cast<uint8_t>(frame[i]);
        }

        // Parse the expected checksum after the asterisk
        std::string checksumStr = frame.substr(starPos + 1);
        // Remove trailing newline if present
        while (!checksumStr.empty() &&
               (checksumStr.back() == '\n' || checksumStr.back() == '\r')) {
            checksumStr.pop_back();
        }

        try {
            int expected = std::stoi(checksumStr);
            return computed == static_cast<uint8_t>(expected);
        } catch (...) {
            return false;
        }
    }

    // Simulate a command-response exchange
    // (In production, this would write/read from a serial port file descriptor)
    struct ExchangeResult {
        SerialFrame sent;
        SerialResponse response;
        bool success = false;
        double roundTripMs = 0;
    };

    static ExchangeResult simulateExchange(
        const std::string& cmd,
        int lineNumber,
        const std::string& simulatedResponse = "ok\n"
    ) {
        ExchangeResult result;
        result.sent = frameCommand(cmd, lineNumber);
        result.response = parseResponse(simulatedResponse);
        result.success = (result.response.type == SerialResponse::OK);
        result.roundTripMs = 0.5; // Simulated latency
        return result;
    }

private:
    // Parse temperature response: "T:200.0/200.0 B:60.0/60.0"
    static void parseTemperature(const std::string& line, SerialResponse& resp) {
        std::istringstream iss(line);
        std::string token;
        while (iss >> token) {
            if (token.substr(0, 2) == "T:") {
                parseTemp(token.substr(2), resp.hotendTemp, resp.hotendTarget);
            }
            else if (token.substr(0, 2) == "B:") {
                parseTemp(token.substr(2), resp.bedTemp, resp.bedTarget);
            }
        }
    }

    // Parse "200.0/200.0" into current and target
    static void parseTemp(const std::string& s, float& current, float& target) {
        size_t slashPos = s.find('/');
        if (slashPos != std::string::npos) {
            try {
                current = std::stof(s.substr(0, slashPos));
                target = std::stof(s.substr(slashPos + 1));
            } catch (...) {}
        }
    }
};

} // namespace PrinterOS

#endif // PRINTEROS_SERIAL_PROTOCOL_H
