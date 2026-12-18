#pragma once
#include <QColor>
#include <QElapsedTimer>
#include <QOpenGLWidget>
#include <QSet>
#include <QTimer>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>
#include "GamepadInput.h"
#include "GpuCapabilities.h"
#include "UnderwaterAudio.h"

#ifdef Q_OS_MACOS
#include "MacMouseCapture.h"
#endif

class DeepDiveEngine;
class DeepDiveRender;
class PauseMenuOverlay;
class QLabel;
class QProgressBar;

enum class MultiplayerMode : int {
    SinglePlayer = 0,
    KeyboardAndGamepad = 1,
    TwoGamepads = 2
};

class DeepDiveWidget : public QOpenGLWidget {
    Q_OBJECT
public:
    explicit DeepDiveWidget(std::vector<AdapterCapability> adapters = {}, QWidget* parent = nullptr);
    ~DeepDiveWidget() override;

    MultiplayerMode multiplayerMode() const { return m_mpMode; }
    void setMultiplayerMode(MultiplayerMode mode);
    void reunitePlayers();

protected:
    void initializeGL() override;
    void resizeGL(int w, int h) override;
    void paintGL() override;

    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    struct PendingWorldLoad;

    bool shouldCaptureMouse() const;
    int playerGamepadIndex(int playerIdx) const;
    void handleGamepadWorldAction(const GamepadState& gp, int ownerPlayerIdx, int padIndex);

    void applySystemColorSchemeBackground();
    void createHudOverlay();
    void updateHudGeometry();
    void setHudVisible(bool visible);
    void updateHudOverlay();
    void createLoadingOverlay();
    void updateLoadingIconPixmap();
    void setLoadingOverlayVisible(bool visible, const QString& text = {});
    void toggleFullscreen();
    void setMouseCapture(bool enable);
    void beginInitialStartup();
    void runNextInitStep();
    void startAsyncWorldLoad(uint32_t seed, bool generateRockTex, bool probeAdapters = false);
    void tryFinishLoading();
    void applyNativeWindowIcon();
    void createPauseMenuOverlay();
    void createPhotoHintOverlay();
    void updatePhotoHintGeometry();
    void enterPauseMenu();
    void resumeFromPauseMenu();
    void enterPhotoMode();
    void exitPhotoModeToMenu();
    void savePhotoScreenshot();

    enum class AppMode {
        Playing,
        PausedMenu,
        PhotoMode
    };

    AppMode           m_appMode          = AppMode::Playing;
    MultiplayerMode   m_mpMode           = MultiplayerMode::SinglePlayer;
    PauseMenuOverlay* m_pauseMenu        = nullptr;
    QLabel*           m_photoHintLabel   = nullptr;
    bool              m_photoHintVisible = true;
    float             m_menuStickCooldown = 0.0f;

    bool m_nativeIconApplied = false;

    std::unique_ptr<DeepDiveEngine> m_engine;
    std::unique_ptr<DeepDiveRender> m_render;
    std::vector<AdapterCapability> m_adapters;
    uint32_t m_seed = 42u;

    QColor m_windowBgColor{18, 22, 28};
    bool m_hudVisible = false;
    bool m_wasMaximizedBeforeFullscreen = false;

    // HUD overlay widgets (composited by Qt without invoking QPainter inside paintGL)
    QLabel* m_hudLabel   = nullptr;
    QLabel* m_hudP2Label = nullptr;
    qint64 m_lastHudUpdateNs = 0;

    // Loading overlay (indeterminate progress bar) and background generation thread
    QWidget* m_loadingOverlay = nullptr;
    QLabel* m_loadingIconLabel = nullptr;
    QLabel* m_loadingLabel = nullptr;
    QProgressBar* m_loadingBar = nullptr;
    std::thread m_loadThread;
    std::atomic<bool> m_destroying{false};
    bool m_isLoading = false;
    bool m_worldReady = false;
    bool m_glContextReady = false;
    bool m_startupScheduled = false;
    bool m_glInitComplete = false;
    int m_initStep = 0;
    std::unique_ptr<PendingWorldLoad> m_pendingLoad;

    // Application subsystems (audio & multi-gamepad input)
    UnderwaterAudioEngine* m_audioEngine = nullptr;
    GamepadInput m_gamepad;
    int m_connectedGamepads = 0;
    std::array<bool, GamepadInput::MAX_GAMEPADS> m_padConnected{{false, false}};
    std::array<bool, GamepadInput::MAX_GAMEPADS> m_padIsXInput{{false, false}};

    // Mouse capture and keyboard state
    bool m_mouseCaptured = false;
    bool m_userReleasedMouse = false;
    bool m_skipNextMouseDelta = false;
    float m_pendingMouseYawDelta = 0.0f;
    float m_pendingMousePitchDelta = 0.0f;
    QSet<int> m_pressedKeys;
#ifdef Q_OS_MACOS
    MacMouseCapture m_macMouseCapture;
#endif

    // Main loop timing and FPS counter
    QTimer m_timer;
    QElapsedTimer m_clock;
    qint64 m_lastFrameNs = 0;
    qint64 m_fpsWindowStartNs = 0;
    int m_fpsFrameCount = 0;
    float m_fps = 60.0f;
};
