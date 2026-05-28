// =============================================================================
// PrinterOS Qt GUI — Application Entry Point
// =============================================================================
//
// Architecture:
//   C++ backend (core/) ←→ PrintBridge (Qt bridge) ←→ QML UI
//
// The bridge exposes printer state, G-code loading, print control
// (start/pause/resume/abort), and temperature monitoring to QML.

#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QObject>
#include <QUrl>
#include <QTimer>

#include "../core/GCodeParser.h"
#include "../core/MotionController.h"
#include "../core/PrintEngine.h"
#include "../core/SerialProtocol.h"

using namespace PrinterOS;

class PrintBridge : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool jobLoaded READ jobLoaded NOTIFY jobChanged)
    Q_PROPERTY(QString fileName READ fileName NOTIFY jobChanged)
    Q_PROPERTY(int commandCount READ commandCount NOTIFY jobChanged)
    Q_PROPERTY(int layerCount READ layerCount NOTIFY jobChanged)
    Q_PROPERTY(int moveCount READ moveCount NOTIFY jobChanged)
    Q_PROPERTY(float totalDistance READ totalDistance NOTIFY jobChanged)
    Q_PROPERTY(float totalFilament READ totalFilament NOTIFY jobChanged)

    Q_PROPERTY(bool isPrinting READ isPrinting NOTIFY stateChanged)
    Q_PROPERTY(bool isPaused READ isPaused NOTIFY stateChanged)
    Q_PROPERTY(float posX READ posX NOTIFY stateChanged)
    Q_PROPERTY(float posY READ posY NOTIFY stateChanged)
    Q_PROPERTY(float posZ READ posZ NOTIFY stateChanged)
    Q_PROPERTY(float hotendTemp READ hotendTemp NOTIFY stateChanged)
    Q_PROPERTY(float hotendTarget READ hotendTarget NOTIFY stateChanged)
    Q_PROPERTY(float bedTemp READ bedTemp NOTIFY stateChanged)
    Q_PROPERTY(float bedTarget READ bedTarget NOTIFY stateChanged)
    Q_PROPERTY(float fanSpeed READ fanSpeed NOTIFY stateChanged)
    Q_PROPERTY(float progress READ progress NOTIFY stateChanged)
    Q_PROPERTY(int currentLayer READ currentLayer NOTIFY stateChanged)
    Q_PROPERTY(int currentCommand READ currentCommand NOTIFY stateChanged)

public:
    explicit PrintBridge(QObject* parent = nullptr) : QObject(parent) {
        engine_.onLog([this](const std::string& msg) {
            emit logMessage(QString::fromStdString(msg));
        });

        // Poll printer state every 100ms for UI updates
        pollTimer_ = new QTimer(this);
        connect(pollTimer_, &QTimer::timeout, this, [this]() {
            emit stateChanged();
        });
        pollTimer_->start(100);
    }

    ~PrintBridge() { engine_.abort(); }

    // Job info
    bool jobLoaded() const { return !parseResult_.commands.empty(); }
    QString fileName() const { return fileName_; }
    int commandCount() const { return parseResult_.commands.size(); }
    int layerCount() const { return parseResult_.layers.size(); }
    int moveCount() const { return parseResult_.moveCount; }
    float totalDistance() const { return parseResult_.totalDistance; }
    float totalFilament() const { return parseResult_.totalExtrusion; }

    // Printer state
    bool isPrinting() const { return engine_.isRunning(); }
    bool isPaused() const { return engine_.isPaused(); }
    float posX() const { return engine_.getState().x; }
    float posY() const { return engine_.getState().y; }
    float posZ() const { return engine_.getState().z; }
    float hotendTemp() const { return engine_.getState().hotendTemp; }
    float hotendTarget() const { return engine_.getState().hotendTarget; }
    float bedTemp() const { return engine_.getState().bedTemp; }
    float bedTarget() const { return engine_.getState().bedTarget; }
    float fanSpeed() const { return engine_.getState().fanSpeed; }
    float progress() const { return engine_.getState().progressPercent(); }
    int currentLayer() const { return engine_.getState().currentLayer; }
    int currentCommand() const { return engine_.getState().currentCommand; }

    // Load G-code file
    Q_INVOKABLE bool loadFile(const QString& filepath) {
        try {
            std::string path = filepath.toStdString();
            if (path.substr(0, 7) == "file://") path = path.substr(7);

            parseResult_ = GCodeParser::parse(path);
            fileName_ = QString::fromStdString(
                path.substr(path.find_last_of('/') + 1)
            );
            emit jobChanged();
            return true;
        } catch (...) {
            return false;
        }
    }

    // Print control
    Q_INVOKABLE void startPrint() {
        if (!jobLoaded()) return;
        engine_.loadJobFromString(""); // Reset
        // Re-parse and start
        engine_.onLog([this](const std::string& msg) {
            emit logMessage(QString::fromStdString(msg));
        });
        engine_.start();
    }

    Q_INVOKABLE void pausePrint() { engine_.pause(); }
    Q_INVOKABLE void resumePrint() { engine_.resume(); }
    Q_INVOKABLE void abortPrint() { engine_.abort(); }

    // Get G-code lines for preview
    Q_INVOKABLE QVariantList getGCodeMoves(int layerIndex) {
        QVariantList moves;
        if (layerIndex < 0 || layerIndex >= static_cast<int>(parseResult_.layers.size()))
            return moves;

        const auto& layer = parseResult_.layers[layerIndex];
        for (int i = layer.startCommand; i <= layer.endCommand; i++) {
            const auto& cmd = parseResult_.commands[i];
            if (!cmd.isMove()) continue;
            QVariantMap move;
            move["x"] = cmd.hasX ? cmd.x : 0;
            move["y"] = cmd.hasY ? cmd.y : 0;
            move["isExtrusion"] = cmd.isExtrusion();
            moves.append(move);
        }
        return moves;
    }

    // Serial protocol demo
    Q_INVOKABLE QVariantMap sendSerialCommand(const QString& cmd, int lineNum) {
        auto result = SerialProtocol::simulateExchange(
            cmd.toStdString(), lineNum
        );
        QVariantMap map;
        map["sent"] = QString::fromStdString(result.sent.framed);
        map["response"] = QString::fromStdString(result.response.raw);
        map["checksumValid"] = SerialProtocol::validateChecksum(result.sent.framed);
        map["success"] = result.success;
        return map;
    }

signals:
    void jobChanged();
    void stateChanged();
    void logMessage(const QString& msg);

private:
    PrintEngine engine_;
    GCodeParser::ParseResult parseResult_;
    QString fileName_;
    QTimer* pollTimer_;
};

int main(int argc, char* argv[]) {
    QGuiApplication app(argc, argv);
    app.setApplicationName("PrinterOS");
    app.setOrganizationName("PrinterOS");

    PrintBridge bridge;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("printBridge", &bridge);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));

    if (engine.rootObjects().isEmpty()) return -1;
    return app.exec();
}

#include "main.moc"
