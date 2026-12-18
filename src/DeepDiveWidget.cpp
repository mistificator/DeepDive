#include "DeepDiveWidget.h"
#include "AppIcon.h"
#include "DeepDiveEngine.h"
#include "DeepDiveRender.h"
#include "PauseMenuOverlay.h"
#include "WorldGenerator.h"
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QFocusEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPalette>
#include <QProgressBar>
#include <QResizeEvent>
#include <QShowEvent>
#include <QStandardPaths>
#include <QStyleHints>
#include <QtGlobal>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

int mapSet1ScanCodeToQtKey(quint32 sc) {
    switch (sc) {
    case 0x29: return Qt::Key_QuoteLeft; // ` / ~ / ё
    case 0x0C: return Qt::Key_Minus;     // - / _
    case 0x0D: return Qt::Key_Equal;     // = / +
    case 0x11: return Qt::Key_W;
    case 0x13: return Qt::Key_R;
    case 0x14: return Qt::Key_T;
    case 0x15: return Qt::Key_Y;
    case 0x19: return Qt::Key_P;
    case 0x1E: return Qt::Key_A;
    case 0x1F: return Qt::Key_S;
    case 0x20: return Qt::Key_D;
    case 0x21: return Qt::Key_F;
    case 0x23: return Qt::Key_H;
    case 0x25: return Qt::Key_K;
    case 0x26: return Qt::Key_L;
    case 0x2E: return Qt::Key_C;
    case 0x30: return Qt::Key_B;
    case 0x32: return Qt::Key_M;
    default:   return 0;
    }
}

int resolvePhysicalKey(const QKeyEvent* event) {
    const int k = event->key();

    const bool isDeadKey = (k >= 0x01001250 && k <= 0x0100126F);
    if (k == Qt::Key_Space ||
        (k >= Qt::Key_Escape && k != Qt::Key_unknown && !isDeadKey)) {
        return k;
    }

#if defined(Q_OS_WIN)
    if (const int mapped = mapSet1ScanCodeToQtKey(event->nativeScanCode())) {
        return mapped;
    }
    const quint32 vk = event->nativeVirtualKey();
    if (vk >= 'A' && vk <= 'Z') {
        return static_cast<int>(vk);
    }
    switch (vk) {
    case 0xC0: return Qt::Key_QuoteLeft;
    case 0xBB: return Qt::Key_Equal;
    case 0xBD: return Qt::Key_Minus;
    case 0x6B: return Qt::Key_Plus;
    case 0x6D: return Qt::Key_Minus;
    default:   break;
    }
#elif defined(Q_OS_LINUX)
    const quint32 sc = event->nativeScanCode();
    if (sc >= 8u) {
        if (const int mapped = mapSet1ScanCodeToQtKey(sc - 8u)) {
            return mapped;
        }
    }
#elif defined(Q_OS_MACOS)
    switch (event->nativeVirtualKey()) {
    case 0x32: return Qt::Key_QuoteLeft;
    case 0x1B: return Qt::Key_Minus;
    case 0x18: return Qt::Key_Equal;
    case 0x0D: return Qt::Key_W;
    case 0x0F: return Qt::Key_R;
    case 0x11: return Qt::Key_T;
    case 0x10: return Qt::Key_Y;
    case 0x23: return Qt::Key_P;
    case 0x00: return Qt::Key_A;
    case 0x01: return Qt::Key_S;
    case 0x02: return Qt::Key_D;
    case 0x03: return Qt::Key_F;
    case 0x04: return Qt::Key_H;
    case 0x28: return Qt::Key_K;
    case 0x25: return Qt::Key_L;
    case 0x08: return Qt::Key_C;
    case 0x0B: return Qt::Key_B;
    case 0x2E: return Qt::Key_M;
    default:   break;
    }
#endif

    return k;
}

} // namespace

struct DeepDiveWidget::PendingWorldLoad {
    std::vector<AdapterCapability> adapters;
    std::vector<uint8_t> rockRgba;
    WorldData world;
    uint32_t seed = 42u;
    bool generateRockTex = false;
};

DeepDiveWidget::DeepDiveWidget(std::vector<AdapterCapability> adapters, QWidget* parent)
    : QOpenGLWidget(parent),
    m_engine(std::make_unique<DeepDiveEngine>()),
    m_render(std::make_unique<DeepDiveRender>()),
    m_adapters(std::move(adapters)) {
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_InputMethodEnabled, false);
    setMouseTracking(true);
    setMinimumSize(1280, 720);

    applySystemColorSchemeBackground();
    createHudOverlay();
    createPhotoHintOverlay();
    createPauseMenuOverlay();
    createLoadingOverlay();

    connect(&m_timer, &QTimer::timeout, this, QOverload<>::of(&DeepDiveWidget::update));
    m_clock.start();
}

DeepDiveWidget::~DeepDiveWidget() {
    m_destroying.store(true);
    m_timer.stop();
    if (m_loadThread.joinable()) {
        m_loadThread.join();
    }
    m_pendingLoad.reset();

    setMouseCapture(false);
    if (!m_glContextReady || !context()) {
        return;
    }

    makeCurrent();
    if (m_render) {
        m_render->cleanup();
    }
    doneCurrent();
}

bool DeepDiveWidget::shouldCaptureMouse() const {
    if (m_appMode == AppMode::PhotoMode) {
        return true;
    }
    if (m_appMode == AppMode::Playing) {
        return m_mpMode != MultiplayerMode::TwoGamepads;
    }
    return false;
}

int DeepDiveWidget::playerGamepadIndex(int playerIdx) const {
    if (m_mpMode == MultiplayerMode::SinglePlayer) {
        return (playerIdx == 0) ? 0 : -1;
    }
    if (m_mpMode == MultiplayerMode::KeyboardAndGamepad) {
        return (playerIdx == 1) ? 0 : -1;
    }
    // TwoGamepads: P1 -> pad 0, P2 -> pad 1
    return (playerIdx == 0 || playerIdx == 1) ? playerIdx : -1;
}

void DeepDiveWidget::setMultiplayerMode(MultiplayerMode mode) {
    m_mpMode = mode;
    const bool enableMp = (mode != MultiplayerMode::SinglePlayer);
    if (m_engine) {
        m_engine->setMultiplayerEnabled(enableMp);
    }
    if (m_pauseMenu) {
        m_pauseMenu->setMultiplayerMode(static_cast<int>(mode));
    }
    m_pendingMouseYawDelta = 0.0f;
    m_pendingMousePitchDelta = 0.0f;
    m_lastHudUpdateNs = 0;

    if (m_appMode == AppMode::Playing) {
        if (shouldCaptureMouse() && !m_userReleasedMouse && isActiveWindow()) {
            setMouseCapture(true);
        } else {
            setMouseCapture(false);
        }
    }
    setHudVisible(m_hudVisible);
}

void DeepDiveWidget::reunitePlayers() {
    if (m_engine) {
        m_engine->reunitePlayers();
    }
}

void DeepDiveWidget::handleGamepadWorldAction(const GamepadState& gp,
                                              int ownerPlayerIdx,
                                              int padIndex) {
    if (gp.cycleCamera)     { m_engine->cycleCameraMode(ownerPlayerIdx); m_lastHudUpdateNs = 0; }
    if (gp.toggleBiome)     { m_engine->cycleBiome();                    m_lastHudUpdateNs = 0; }
    if (gp.togglePostFx)    { m_render->togglePostProcess();             m_lastHudUpdateNs = 0; }
    if (gp.toggleShadows)   { m_render->toggleShadows();                 m_lastHudUpdateNs = 0; }
    if (gp.toggleHud)       { setHudVisible(!m_hudVisible); }
    if (gp.toggleWireframe) { m_render->toggleWireframe();               m_lastHudUpdateNs = 0; }
    if (gp.toggleMute && m_audioEngine) { m_audioEngine->toggleMusicMute();    m_lastHudUpdateNs = 0; }
    if (gp.volumeUp   && m_audioEngine) { m_audioEngine->adjustVolume(0.05f);  m_lastHudUpdateNs = 0; }
    if (gp.volumeDown && m_audioEngine) { m_audioEngine->adjustVolume(-0.05f); m_lastHudUpdateNs = 0; }
    if (gp.summonWhale) {
        m_engine->summonWhaleNearPlayer(ownerPlayerIdx);
        if (m_audioEngine) m_audioEngine->triggerWhaleCall();
        m_gamepad.triggerRumbleFor(padIndex, 0.42f, 0.14f, 0.35f);
    }
}

void DeepDiveWidget::applySystemColorSchemeBackground() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    const Qt::ColorScheme scheme = QGuiApplication::styleHints()->colorScheme();
    const bool isDark = (scheme == Qt::ColorScheme::Dark) ||
                        (scheme == Qt::ColorScheme::Unknown &&
                         palette().color(QPalette::Window).lightness() < 128);
#else
    const bool isDark = palette().color(QPalette::Window).lightness() < 128;
#endif

    m_windowBgColor = isDark ? QColor(18, 22, 28) : QColor(242, 244, 248);

    QPalette pal = palette();
    pal.setColor(QPalette::Window, m_windowBgColor);
    pal.setColor(QPalette::Base, m_windowBgColor);
    setPalette(pal);
    setAutoFillBackground(true);
}

void DeepDiveWidget::createHudOverlay() {
    m_hudLabel = new QLabel(this);
    m_hudLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_hudLabel->setAttribute(Qt::WA_StyledBackground, true);
    m_hudLabel->setFocusPolicy(Qt::NoFocus);
    m_hudLabel->setTextFormat(Qt::PlainText);
    m_hudLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_hudLabel->setStyleSheet(
        "QLabel {"
        "  background-color: rgba(5, 22, 32, 165);"
        "  color: rgba(210, 245, 255, 230);"
        "  font-family: 'Consolas', monospace;"
        "  font-size: 10pt;"
        "  font-weight: bold;"
        "  padding: 4px 10px;"
        "}"
        );
    m_hudLabel->hide();

    m_hudP2Label = new QLabel(this);
    m_hudP2Label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_hudP2Label->setAttribute(Qt::WA_StyledBackground, true);
    m_hudP2Label->setFocusPolicy(Qt::NoFocus);
    m_hudP2Label->setTextFormat(Qt::PlainText);
    m_hudP2Label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_hudP2Label->setStyleSheet(
        "QLabel {"
        "  background-color: rgba(5, 26, 22, 170);"
        "  color: rgba(190, 255, 215, 235);"
        "  border-left: 3px solid rgba(50, 235, 130, 210);"
        "  font-family: 'Consolas', monospace;"
        "  font-size: 10pt;"
        "  font-weight: bold;"
        "  padding: 3px 10px;"
        "}"
        );
    m_hudP2Label->hide();

    updateHudGeometry();
}

void DeepDiveWidget::updateHudGeometry() {
    const int hudW = std::max(600, width() - 28);
    if (m_hudLabel) {
        m_hudLabel->setGeometry(14, 14, hudW, 68);
    }
    if (m_hudP2Label) {
        const int p2Y = (height() / 2) + 12;
        m_hudP2Label->setGeometry(14, p2Y, hudW, 28);
    }
}

void DeepDiveWidget::setHudVisible(bool visible) {
    m_hudVisible = visible;
    if (!m_hudLabel) return;

    const bool showNow = m_hudVisible && m_worldReady && !m_isLoading && m_appMode == AppMode::Playing;
    if (showNow) {
        updateHudGeometry();
        m_lastHudUpdateNs = 0;
        updateHudOverlay();
        m_hudLabel->show();
        m_hudLabel->raise();

        if (m_hudP2Label) {
            if (m_engine && m_engine->isMultiplayer()) {
                m_hudP2Label->show();
                m_hudP2Label->raise();
            } else {
                m_hudP2Label->hide();
            }
        }
        if (m_loadingOverlay && m_loadingOverlay->isVisible()) {
            m_loadingOverlay->raise();
        }
    } else {
        m_hudLabel->hide();
        if (m_hudP2Label) {
            m_hudP2Label->hide();
        }
    }
}

void DeepDiveWidget::updateHudOverlay() {
    if (!m_hudLabel || !m_engine) return;

    const QString audioStatus = m_audioEngine
                                    ? QString("%1% | Music: %2")
                                          .arg(qRound(m_audioEngine->volume() * 100.0f))
                                          .arg(m_audioEngine->isMusicMuted() ? "OFF" : "ON")
                                    : QString("OFF");

    QString padStatus = "OFF";
    if (m_connectedGamepads == 1) {
        padStatus = m_padIsXInput[0] ? "XInput" : "HID";
    } else if (m_connectedGamepads >= 2) {
        padStatus = QString("%1+%2")
        .arg(m_padIsXInput[0] ? "XI" : "HID")
            .arg(m_padIsXInput[1] ? "XI" : "HID");
    }

    const char* tessStatus = !m_render->tessellationSupported()
                                 ? "N/A"
                                 : (m_render->tessellationEnabled() ? "ON" : "OFF");

    auto formatPlayerSummary = [&](int pi) -> QString {
        const QString depthOrAlt = m_engine->isPlayerAirborne(pi)
        ? QString("Alt: +%1m").arg(qRound(std::max(0.0f, m_engine->surfaceAltitude(pi))))
        : QString("Depth: %1m").arg(qRound(m_engine->diveDepth(pi)));
        const QString viewTag = m_engine->hasPlayerAvatar(pi)
                                    ? QString(" [%1]").arg(m_engine->thirdPersonViewName(pi))
                                    : QString();
        const QString lightsTag = (m_engine->cameraMode(pi) == CameraMode::ThirdPersonBathyscaphe)
                                      ? (m_engine->isHeadlightEnabled(pi) ? QString(" [Lights: ON]") : QString(" [Lights: OFF]"))
                                      : QString();
        QString statusTag;
        if (m_engine->bulletTimeFactor() > 0.15f) {
            statusTag = QString(" [BULLET-TIME %1x]").arg(m_engine->timeScale(), 0, 'f', 2);
        } else if (m_engine->isPlayerColliding(pi)) {
            statusTag = " [COLLISION]";
        }
        return QString("Cam: %1%2%3 | %4 | R: %5m%6")
            .arg(m_engine->cameraModeName(pi))
            .arg(viewTag)
            .arg(lightsTag)
            .arg(depthOrAlt)
            .arg(qRound(m_engine->radialDistance(pi)))
            .arg(statusTag);
    };

    const FrameRenderStats& st = m_render->stats();
    const bool mp = m_engine->isMultiplayer();
    const QString mpTag = !mp
                              ? QString()
                              : (m_mpMode == MultiplayerMode::KeyboardAndGamepad
                                     ? QString(" | 2P: KB+Pad")
                                     : QString(" | 2P: 2 Pads"));

    const QString p1Prefix = mp ? QString("P1 (Blue) | ") : QString();
    const QString hud = QString(
                            "GPU: %1 | GL %2.%3 | %4x MSAA | Tess: %5 | Shadows: %6 | PostFX: %7 | Audio: %8 | Pad: %9%10 | FPS: %11\n"
                            "Chunks: %12/%13 (LOD0:%14 LOD1:%15 LOD2:%16 LOD3:%17) | Props: %18 | Tris: %19k | Fish: %20+%21 | Mantas: %22+%23 | Anglers: %24 | Gulls: %25 | Crabs: %26\n"
                            "%27%28 | Seed: %29 | Biome: %30 | [C/L3] Cam [Y] View [H] Lights [`] HUD [F/R3] Wire [T] Tess [B] Biome [K] Whale [Alt+Enter] FS"
                            )
                            .arg(m_render->glRendererInfo())
                            .arg(m_render->glMajorVersion())
                            .arg(m_render->glMinorVersion())
                            .arg(m_render->activeSamples())
                            .arg(tessStatus)
                            .arg(m_render->shadowsEnabled() ? "ON" : "OFF")
                            .arg(m_render->postProcessEnabled() ? "ON" : "OFF")
                            .arg(audioStatus)
                            .arg(padStatus)
                            .arg(mpTag)
                            .arg(qRound(m_fps))
                            .arg(st.visibleChunks)
                            .arg(st.totalChunks)
                            .arg(st.lodCounts[0])
                            .arg(st.lodCounts[1])
                            .arg(st.lodCounts[2])
                            .arg(st.lodCounts[3])
                            .arg(st.visibleInstProps)
                            .arg(st.drawnTriangles / 1000.0, 0, 'f', 1)
                            .arg(st.visibleFishLod0)
                            .arg(st.visibleFishLod1)
                            .arg(st.visibleMantaLod0)
                            .arg(st.visibleMantaLod1)
                            .arg(st.visibleAnglers)
                            .arg(st.visibleSeagulls)
                            .arg(st.visibleCrabs)
                            .arg(p1Prefix)
                            .arg(formatPlayerSummary(0))
                            .arg(m_seed)
                            .arg(m_engine->biomeName());

    m_hudLabel->setText(hud);

    if (m_hudP2Label) {
        if (mp) {
            const int p2Pad = playerGamepadIndex(1);
            const bool p2PadOk = (p2Pad >= 0 && p2Pad < GamepadInput::MAX_GAMEPADS && m_padConnected[p2Pad]);
            const QString p2Ctrl = p2PadOk
                                       ? QString("Pad %1 (%2)").arg(p2Pad + 1).arg(m_padIsXInput[p2Pad] ? "XInput" : "HID")
                                       : QString("Pad %1 (Disconnected)").arg(p2Pad + 1);
            const float partnerDist = (m_engine->playerPosition(0) - m_engine->playerPosition(1)).length();
            m_hudP2Label->setText(
                QString("P2 (Green) | %1 | Dist to P1: %2m | Input: %3 | [L3] Cam [LB] Whale [Start] Menu")
                    .arg(formatPlayerSummary(1))
                    .arg(qRound(partnerDist))
                    .arg(p2Ctrl));
            if (m_hudLabel->isVisible() && !m_hudP2Label->isVisible()) {
                m_hudP2Label->show();
                m_hudP2Label->raise();
            }
        } else {
            m_hudP2Label->hide();
        }
    }
}

void DeepDiveWidget::createLoadingOverlay() {
    m_loadingOverlay = new QWidget(this);
    m_loadingOverlay->setAttribute(Qt::WA_StyledBackground, true);
    m_loadingOverlay->setStyleSheet(
        "QWidget { background-color: rgb(4, 18, 28); }"
        "QLabel { color: rgb(205, 242, 255); font-family: 'Segoe UI'; background: transparent; }"
        "QProgressBar { border: 1px solid rgba(110, 215, 235, 110); border-radius: 6px; "
        "               background-color: rgba(8, 36, 52, 220); height: 14px; }"
        "QProgressBar::chunk { background-color: qlineargradient(x1:0, y1:0, x2:1, y2:0, "
        "                      stop:0 rgb(30, 175, 195), stop:1 rgb(115, 240, 225)); border-radius: 5px; }"
        );

    auto* layout = new QVBoxLayout(m_loadingOverlay);
    layout->setAlignment(Qt::AlignCenter);
    layout->setSpacing(14);

    m_loadingIconLabel = new QLabel(m_loadingOverlay);
    m_loadingIconLabel->setAlignment(Qt::AlignCenter);
    m_loadingIconLabel->setFixedSize(112, 112);
    updateLoadingIconPixmap();

    auto* title = new QLabel("Deep Dive", m_loadingOverlay);
    title->setAlignment(Qt::AlignCenter);
    title->setStyleSheet("font-size: 26px; font-weight: 600; letter-spacing: 2px;");

    m_loadingLabel = new QLabel("Preparing underwater world...", m_loadingOverlay);
    m_loadingLabel->setAlignment(Qt::AlignCenter);
    m_loadingLabel->setStyleSheet("font-size: 13px; color: rgba(190, 235, 248, 200);");

    m_loadingBar = new QProgressBar(m_loadingOverlay);
    m_loadingBar->setRange(0, 0);
    m_loadingBar->setTextVisible(false);
    m_loadingBar->setFixedWidth(360);

    layout->addWidget(m_loadingIconLabel, 0, Qt::AlignCenter);
    layout->addWidget(title);
    layout->addWidget(m_loadingLabel);
    layout->addWidget(m_loadingBar, 0, Qt::AlignCenter);

    m_loadingOverlay->setGeometry(rect());
    m_loadingOverlay->show();
    m_loadingOverlay->raise();
}

void DeepDiveWidget::updateLoadingIconPixmap() {
    if (!m_loadingIconLabel) return;
    m_loadingIconLabel->setPixmap(AppIcon::createPixmap(112, devicePixelRatioF()));
}

void DeepDiveWidget::setLoadingOverlayVisible(bool visible, const QString& text) {
    if (!m_loadingOverlay) return;
    if (!text.isEmpty() && m_loadingLabel) {
        m_loadingLabel->setText(text);
    }
    m_loadingOverlay->setGeometry(rect());
    m_loadingOverlay->setVisible(visible);
    if (visible) {
        updateLoadingIconPixmap();
        m_loadingOverlay->raise();
    }
}

void DeepDiveWidget::toggleFullscreen() {
    QWidget* win = window();
    if (!win) return;

    const bool wasCaptured = m_mouseCaptured;
    if (wasCaptured) {
        m_skipNextMouseDelta = true;
    }

    if (win->isFullScreen()) {
        if (m_wasMaximizedBeforeFullscreen) {
            win->showMaximized();
        } else {
            win->showNormal();
        }
    } else {
        m_wasMaximizedBeforeFullscreen = win->isMaximized();
        win->showFullScreen();
    }

    if (wasCaptured) {
        QTimer::singleShot(0, this, [this]() {
            if (m_mouseCaptured && isActiveWindow()) {
                m_skipNextMouseDelta = true;
                const QPoint globalCenter = mapToGlobal(QPoint(width() / 2, height() / 2));
#ifdef Q_OS_MACOS
                m_macMouseCapture.recenter(static_cast<double>(globalCenter.x()),
                                           static_cast<double>(globalCenter.y()));
#else
                QCursor::setPos(globalCenter);
#endif
            }
        });
    }
}

void DeepDiveWidget::setMouseCapture(bool enable) {
    if (enable) {
        if (!isVisible() || width() < 4 || height() < 4) return;
        m_mouseCaptured = true;
        m_skipNextMouseDelta = true;
        setCursor(Qt::BlankCursor);
        const QPoint globalCenter = mapToGlobal(QPoint(width() / 2, height() / 2));
#ifdef Q_OS_MACOS
        m_macMouseCapture.setCaptured(
            true,
            static_cast<double>(globalCenter.x()),
            static_cast<double>(globalCenter.y()),
            [this](float dx, float dy) {
                if (!m_worldReady || m_isLoading || m_appMode == AppMode::PausedMenu || !shouldCaptureMouse()) {
                    return;
                }
                m_pendingMouseYawDelta += dx * 0.0028f;
                m_pendingMousePitchDelta -= dy * 0.0028f;
            }
            );
#else
        QCursor::setPos(globalCenter);
#endif
    } else {
        m_mouseCaptured = false;
        m_skipNextMouseDelta = false;
#ifdef Q_OS_MACOS
        m_macMouseCapture.setCaptured(false, 0.0, 0.0);
#endif
        unsetCursor();
    }
}

void DeepDiveWidget::initializeGL() {
    m_render->initializeGLContext();
    m_glContextReady = true;
    setAutoFillBackground(false);

    if (!m_startupScheduled) {
        m_startupScheduled = true;
        QTimer::singleShot(30, this, &DeepDiveWidget::beginInitialStartup);
    }
}

void DeepDiveWidget::beginInitialStartup() {
    if (m_destroying.load()) return;

    startAsyncWorldLoad(m_seed, true, m_adapters.empty());

    m_initStep = 0;
    QTimer::singleShot(0, this, &DeepDiveWidget::runNextInitStep);
}

void DeepDiveWidget::runNextInitStep() {
    if (m_destroying.load() || !m_glContextReady) return;

    auto setStatus = [this](const QString& text) {
        if (m_loadingLabel && m_isLoading) {
            m_loadingLabel->setText(text);
        }
    };

    switch (m_initStep) {
    case 0:
        setStatus("Initializing OpenGL...");
        makeCurrent();
        m_render->initBaseResources(m_adapters);
        doneCurrent();
        break;

    case 1:
        setStatus("Compiling shadow shaders...");
        makeCurrent();
        m_render->compileShadowShaders();
        doneCurrent();
        break;

    case 2:
        setStatus("Compiling environment shaders...");
        makeCurrent();
        m_render->compileEnvironmentShaders();
        doneCurrent();
        break;

    case 3:
        setStatus("Compiling water and lighting shaders...");
        makeCurrent();
        m_render->compileWaterAndLightShaders();
        doneCurrent();
        break;

    case 4:
        setStatus("Compiling post-processing shaders...");
        makeCurrent();
        m_render->compilePostProcessShaders();
        doneCurrent();
        break;

    case 5: {
        setStatus("Preparing render buffers...");
        makeCurrent();
        const qreal dpr = devicePixelRatioF();
        m_render->initRenderBuffers(int(width() * dpr), int(height() * dpr));
        doneCurrent();
        break;
    }

    case 6:
        setStatus("Initializing audio system...");
        if (!m_audioEngine) {
            m_audioEngine = new UnderwaterAudioEngine(this, /*startPaused=*/true);
        }
        break;

    case 7:
        m_glInitComplete = true;
        if (!m_pendingLoad) {
            setStatus("Generating underwater world and textures...");
        }
        tryFinishLoading();
        return;
    }

    ++m_initStep;
    QTimer::singleShot(10, this, &DeepDiveWidget::runNextInitStep);
}

void DeepDiveWidget::startAsyncWorldLoad(uint32_t seed, bool generateRockTex, bool probeAdapters) {
    if (m_isLoading) return;
    if (m_loadThread.joinable()) {
        m_loadThread.join();
    }

    m_isLoading = true;
    m_pendingLoad.reset();
    m_timer.stop();
    m_pressedKeys.clear();
    m_pendingMouseYawDelta = 0.0f;
    m_pendingMousePitchDelta = 0.0f;
    setMouseCapture(false);
    m_gamepad.stopRumble();

    if (m_audioEngine) {
        m_audioEngine->setPaused(true);
    }
    if (m_hudLabel) {
        m_hudLabel->hide();
    }
    if (m_hudP2Label) {
        m_hudP2Label->hide();
    }
    if (m_photoHintLabel) {
        m_photoHintLabel->hide();
    }
    if (m_pauseMenu) {
        m_pauseMenu->hide();
    }
    setLoadingOverlayVisible(true, generateRockTex
                                       ? "Generating underwater world and textures..."
                                       : "Regenerating underwater world...");

    m_loadThread = std::thread([this, seed, generateRockTex, probeAdapters]() {
        auto payload = std::make_shared<PendingWorldLoad>();
        payload->seed = seed;
        payload->generateRockTex = generateRockTex;

        if (probeAdapters && !m_destroying.load()) {
            payload->adapters = GpuUtils::enumerateAndSelectBestGpu();
        }
        if (m_destroying.load()) return;

        if (generateRockTex && !m_destroying.load()) {
            payload->rockRgba = DeepDiveRender::generateRockTextureData(1024);
        }
        if (m_destroying.load()) return;

        payload->world = WorldGenerator::generate(seed);
        if (m_destroying.load()) return;

        QMetaObject::invokeMethod(this, [this, payload]() {
            if (m_destroying.load()) return;
            m_pendingLoad = std::make_unique<PendingWorldLoad>(std::move(*payload));
            tryFinishLoading();
        }, Qt::QueuedConnection);
    });
}

void DeepDiveWidget::tryFinishLoading() {
    if (m_destroying.load() || !m_glInitComplete || !m_pendingLoad) {
        return;
    }

    auto pending = std::move(m_pendingLoad);
    if (!pending->adapters.empty()) {
        m_adapters = std::move(pending->adapters);
    }

    m_engine->setWorld(std::move(pending->world), pending->seed);

    makeCurrent();
    if (!m_adapters.empty()) {
        m_render->refreshGpuCapabilities(m_adapters);
    }
    if (pending->generateRockTex && !pending->rockRgba.empty()) {
        m_render->uploadRockTexture(pending->rockRgba, 1024);
    }
    m_render->uploadWorld(m_engine->world());
    doneCurrent();

    m_worldReady = true;
    m_isLoading = false;
    m_appMode = AppMode::Playing;
    m_userReleasedMouse = false;
    m_lastFrameNs = 0;
    m_fpsWindowStartNs = 0;
    m_fpsFrameCount = 0;
    m_lastHudUpdateNs = 0;

    setLoadingOverlayVisible(false);
    if (m_hudVisible) {
        setHudVisible(true);
    }

    if (m_audioEngine) {
        m_audioEngine->setWorldSeed(pending->seed);
        m_audioEngine->updateState(m_engine->cameraPosition(0).y(),
                                   0.0f,
                                   m_engine->audioBiomeIndex(),
                                   m_engine->isCameraAboveWater(0),
                                   m_engine->timeScale());
        m_audioEngine->setPaused(false);
    }

    m_timer.start(0);
    if (shouldCaptureMouse() && isActiveWindow()) {
        setMouseCapture(true);
    }
    update();
}

void DeepDiveWidget::resizeGL(int w, int h) {
    if (!m_glInitComplete) return;
    const qreal dpr = devicePixelRatioF();
    const int physW = std::max(64, int(w * dpr));
    const int physH = std::max(64, int(h * dpr));
    const bool split = (m_engine && m_engine->isMultiplayer() && m_appMode != AppMode::PhotoMode);
    m_render->resize(physW, split ? std::max(64, physH / 2) : physH);
}

void DeepDiveWidget::applyNativeWindowIcon() {
    if (m_nativeIconApplied) return;
    m_nativeIconApplied = true;

#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    if (!hwnd) return;

    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    const HANDLE hBig = LoadImageW(
        hInst, L"IDI_ICON1", IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
        LR_SHARED);
    const HANDLE hSmall = LoadImageW(
        hInst, L"IDI_ICON1", IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
        LR_SHARED);

    if (hBig) {
        SetClassLongPtrW(hwnd, GCLP_HICON, reinterpret_cast<LONG_PTR>(hBig));
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hBig));
    }
    if (hSmall) {
        SetClassLongPtrW(hwnd, GCLP_HICONSM, reinterpret_cast<LONG_PTR>(hSmall));
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hSmall));
    }
#endif
}

void DeepDiveWidget::createPauseMenuOverlay() {
    m_pauseMenu = new PauseMenuOverlay(this);
    m_pauseMenu->setGeometry(rect());

    connect(m_pauseMenu, &PauseMenuOverlay::resumeRequested,
            this, &DeepDiveWidget::resumeFromPauseMenu);
    connect(m_pauseMenu, &PauseMenuOverlay::photoModeRequested,
            this, &DeepDiveWidget::enterPhotoMode);
    connect(m_pauseMenu, &PauseMenuOverlay::multiplayerModeRequested,
            this, [this](int mode) {
                const int clamped = std::clamp(mode, 0, 2);
                setMultiplayerMode(static_cast<MultiplayerMode>(clamped));
            });
    connect(m_pauseMenu, &PauseMenuOverlay::reunitePlayersRequested,
            this, [this]() {
                reunitePlayers();
                resumeFromPauseMenu();
            });
    connect(m_pauseMenu, &PauseMenuOverlay::exitRequested,
            this, [this]() {
                if (QWidget* win = window()) {
                    win->close();
                } else {
                    close();
                }
            });
}

void DeepDiveWidget::createPhotoHintOverlay() {
    m_photoHintLabel = new QLabel(this);
    m_photoHintLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_photoHintLabel->setAttribute(Qt::WA_StyledBackground, true);
    m_photoHintLabel->setFocusPolicy(Qt::NoFocus);
    m_photoHintLabel->setAlignment(Qt::AlignCenter);
    m_photoHintLabel->setStyleSheet(
        "QLabel {"
        "  background-color: rgba(5, 22, 32, 175);"
        "  color: rgba(215, 245, 255, 235);"
        "  border: 1px solid rgba(105, 215, 235, 95);"
        "  border-radius: 6px;"
        "  font-family: 'Segoe UI';"
        "  font-size: 12px;"
        "  font-weight: 600;"
        "  padding: 6px 16px;"
        "}"
        );
    m_photoHintLabel->setText(
        "PHOTO MODE (WORLD PAUSED)  |  [WASD / Sticks] Move  [Space/Ctrl] Up/Down  "
        "[Shift] Fast  [F12] Screenshot  [`] Hide UI  [Esc / Start] Menu"
        );
    updatePhotoHintGeometry();
    m_photoHintLabel->hide();
}

void DeepDiveWidget::updatePhotoHintGeometry() {
    if (!m_photoHintLabel) return;
    const int barW = std::min(width() - 40, 860);
    const int barH = 34;
    m_photoHintLabel->setGeometry((width() - barW) / 2, height() - barH - 18, barW, barH);
}

void DeepDiveWidget::enterPauseMenu() {
    if (!m_worldReady || m_isLoading) return;

    if (m_appMode == AppMode::PhotoMode) {
        m_engine->exitPhotoMode();
    }

    m_appMode = AppMode::PausedMenu;
    m_pressedKeys.clear();
    m_pendingMouseYawDelta = 0.0f;
    m_pendingMousePitchDelta = 0.0f;
    m_userReleasedMouse = true;
    setMouseCapture(false);
    m_gamepad.stopRumble();

    if (m_audioEngine) {
        m_audioEngine->setPaused(true);
    }

    if (m_hudLabel) m_hudLabel->hide();
    if (m_hudP2Label) m_hudP2Label->hide();
    if (m_photoHintLabel) m_photoHintLabel->hide();

    if (m_pauseMenu) {
        m_pauseMenu->setGeometry(rect());
        m_pauseMenu->setMultiplayerMode(static_cast<int>(m_mpMode));
        m_pauseMenu->setGamepadStatus(m_connectedGamepads, m_padIsXInput[0], m_padIsXInput[1]);
        m_pauseMenu->openMainMenu();
    }
}

void DeepDiveWidget::resumeFromPauseMenu() {
    if (m_appMode == AppMode::PhotoMode) {
        m_engine->exitPhotoMode();
    }

    m_appMode = AppMode::Playing;
    m_pressedKeys.clear();
    m_pendingMouseYawDelta = 0.0f;
    m_pendingMousePitchDelta = 0.0f;
    m_userReleasedMouse = false;

    if (m_pauseMenu) m_pauseMenu->hide();
    if (m_photoHintLabel) m_photoHintLabel->hide();
    if (m_hudVisible) setHudVisible(true);

    if (m_audioEngine) {
        m_audioEngine->setPaused(false);
    }

    if (shouldCaptureMouse() && isActiveWindow()) {
        setMouseCapture(true);
    } else {
        setMouseCapture(false);
    }
}

void DeepDiveWidget::enterPhotoMode() {
    if (!m_worldReady || m_isLoading) return;

    m_appMode = AppMode::PhotoMode;
    m_pressedKeys.clear();
    m_pendingMouseYawDelta = 0.0f;
    m_pendingMousePitchDelta = 0.0f;
    m_userReleasedMouse = false;
    m_gamepad.stopRumble();

    if (m_audioEngine) {
        m_audioEngine->setPaused(true);
    }

    m_engine->enterPhotoMode();

    if (m_pauseMenu) m_pauseMenu->hide();
    if (m_hudLabel) m_hudLabel->hide();
    if (m_hudP2Label) m_hudP2Label->hide();

    if (m_photoHintLabel) {
        m_photoHintVisible = true;
        updatePhotoHintGeometry();
        m_photoHintLabel->show();
        m_photoHintLabel->raise();
    }

    if (isActiveWindow()) {
        setMouseCapture(true);
    }
}

void DeepDiveWidget::exitPhotoModeToMenu() {
    if (m_appMode != AppMode::PhotoMode) return;
    enterPauseMenu();
}

void DeepDiveWidget::savePhotoScreenshot() {
    if (m_appMode != AppMode::PhotoMode) return;

    const bool wasHintVisible = m_photoHintLabel && m_photoHintLabel->isVisible();
    if (wasHintVisible) m_photoHintLabel->hide();

    const QImage shot = grabFramebuffer();

    if (wasHintVisible) {
        m_photoHintLabel->show();
        m_photoHintLabel->raise();
    }

    QString dirPath = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (dirPath.isEmpty()) dirPath = QDir::currentPath();
    QDir().mkpath(dirPath + "/DeepDive");

    const QString fileName = QString("%1/DeepDive/DeepDive_%2.png")
                                 .arg(dirPath, QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss"));
    if (shot.save(fileName) && m_photoHintLabel) {
        const QString defaultText = m_photoHintLabel->text();
        m_photoHintLabel->setText(QString("Screenshot saved: %1").arg(fileName));
        QTimer::singleShot(2200, this, [this, defaultText]() {
            if (m_photoHintLabel && m_appMode == AppMode::PhotoMode) {
                m_photoHintLabel->setText(defaultText);
            }
        });
    }
}

void DeepDiveWidget::showEvent(QShowEvent* event) {
    QOpenGLWidget::showEvent(event);
    applyNativeWindowIcon();
    updateHudGeometry();
    updatePhotoHintGeometry();
    if (m_pauseMenu) {
        m_pauseMenu->setGeometry(rect());
        if (m_pauseMenu->isVisible()) {
            m_pauseMenu->refreshLogo(devicePixelRatioF());
            m_pauseMenu->raise();
        }
    }
    if (m_loadingOverlay) {
        m_loadingOverlay->setGeometry(rect());
        if (m_loadingOverlay->isVisible()) {
            updateLoadingIconPixmap();
            m_loadingOverlay->raise();
        }
    }
}

void DeepDiveWidget::resizeEvent(QResizeEvent* event) {
    QOpenGLWidget::resizeEvent(event);
    updateHudGeometry();
    updatePhotoHintGeometry();
    if (m_pauseMenu) {
        m_pauseMenu->setGeometry(rect());
    }
    if (m_loadingOverlay) {
        m_loadingOverlay->setGeometry(rect());
    }
}

void DeepDiveWidget::paintGL() {
    if (!m_worldReady || m_isLoading) {
        if (m_glContextReady) {
            m_render->clearScreen(static_cast<float>(m_windowBgColor.redF()),
                                  static_cast<float>(m_windowBgColor.greenF()),
                                  static_cast<float>(m_windowBgColor.blueF()));
        }
        return;
    }

    const qint64 nowNs = m_clock.nsecsElapsed();
    const float rawDt = (m_lastFrameNs == 0) ? 0.016f : (nowNs - m_lastFrameNs) * 1e-9f;
    m_lastFrameNs = nowNs;

    if (m_fpsWindowStartNs == 0) {
        m_fpsWindowStartNs = nowNs;
    }
    ++m_fpsFrameCount;
    const double elapsedSec = (nowNs - m_fpsWindowStartNs) * 1e-9;
    if (elapsedSec >= 0.5) {
        m_fps = static_cast<float>(m_fpsFrameCount / elapsedSec);
        m_fpsFrameCount = 0;
        m_fpsWindowStartNs = nowNs;
    }

    const float dt = std::min(rawDt, 0.05f);

    // Poll up to 2 distinct gamepads in all modes (Playing / PausedMenu / PhotoMode)
    const auto pads = m_gamepad.pollAll(dt);
    m_connectedGamepads = m_gamepad.connectedCount();
    for (int i = 0; i < GamepadInput::MAX_GAMEPADS; ++i) {
        m_padConnected[i] = pads[i].connected;
        m_padIsXInput[i]  = pads[i].isXInput;
    }

    const qreal dpr = devicePixelRatioF();
    const int physW = std::max(64, int(width() * dpr));
    const int physH = std::max(64, int(height() * dpr));

    // --- 1. PAUSED MENU MODE (world & audio frozen) ---
    if (m_appMode == AppMode::PausedMenu) {
        if (m_menuStickCooldown > 0.0f) {
            m_menuStickCooldown = std::max(0.0f, m_menuStickCooldown - dt);
        }

        if (m_pauseMenu) {
            m_pauseMenu->setGamepadStatus(m_connectedGamepads, m_padIsXInput[0], m_padIsXInput[1]);

            for (int i = 0; i < GamepadInput::MAX_GAMEPADS; ++i) {
                const auto& gp = pads[i];
                if (!gp.connected) continue;

                if (gp.toggleMenu) {
                    resumeFromPauseMenu();
                    break;
                } else if (gp.menuBack) {
                    m_pauseMenu->handleBack();
                    break;
                } else if (gp.menuConfirm) {
                    m_pauseMenu->activateSelected();
                    break;
                } else {
                    int navY = 0;
                    int navX = 0;
                    if (gp.volumeUp)      navY = -1;
                    if (gp.volumeDown)    navY =  1;
                    if (gp.toggleShadows || gp.tabPrev) navX = -1;
                    if (gp.toggleMute    || gp.tabNext) navX =  1;

                    if (navY == 0 && m_menuStickCooldown <= 0.0f) {
                        if (gp.moveY > 0.55f)       { navY = -1; m_menuStickCooldown = 0.22f; }
                        else if (gp.moveY < -0.55f) { navY =  1; m_menuStickCooldown = 0.22f; }
                    }
                    if (navX == 0 && m_menuStickCooldown <= 0.0f) {
                        if (gp.moveX < -0.55f)      { navX = -1; m_menuStickCooldown = 0.22f; }
                        else if (gp.moveX > 0.55f)  { navX =  1; m_menuStickCooldown = 0.22f; }
                    }

                    if (navY != 0) m_pauseMenu->navigateVertical(navY);
                    if (navX != 0) m_pauseMenu->navigateHorizontal(navX);
                    if (navY != 0 || navX != 0) break;
                }
            }
        }

        m_render->render(*m_engine, physW, physH, defaultFramebufferObject(), false);
        return;
    }

    // --- 2. PHOTO MODE (world & audio frozen, full-screen free camera) ---
    if (m_appMode == AppMode::PhotoMode) {
        const GamepadState& gp = pads[0];
        if (gp.connected) {
            if (gp.toggleMenu || gp.menuBack) {
                exitPhotoModeToMenu();
                m_render->render(*m_engine, physW, physH, defaultFramebufferObject(), false);
                return;
            }
            if (gp.toggleHud && m_photoHintLabel) {
                m_photoHintVisible = !m_photoHintVisible;
                m_photoHintLabel->setVisible(m_photoHintVisible);
            }
            if (gp.menuConfirm) {
                savePhotoScreenshot();
            }
        }

        EngineInput photoInput;
        photoInput.yawDelta   = m_pendingMouseYawDelta;
        photoInput.pitchDelta = m_pendingMousePitchDelta;
        m_pendingMouseYawDelta   = 0.0f;
        m_pendingMousePitchDelta = 0.0f;

        if (m_pressedKeys.contains(Qt::Key_W))       photoInput.moveForward += 1.0f;
        if (m_pressedKeys.contains(Qt::Key_S))       photoInput.moveForward -= 1.0f;
        if (m_pressedKeys.contains(Qt::Key_D))       photoInput.moveRight   += 1.0f;
        if (m_pressedKeys.contains(Qt::Key_A))       photoInput.moveRight   -= 1.0f;
        if (m_pressedKeys.contains(Qt::Key_Space))   photoInput.moveUp      += 1.0f;
        if (m_pressedKeys.contains(Qt::Key_Control)) photoInput.moveUp      -= 1.0f;
        photoInput.sprint = m_pressedKeys.contains(Qt::Key_Shift);

        if (gp.connected) {
            photoInput.yawDelta    += gp.lookX * 2.15f * dt;
            photoInput.pitchDelta  += gp.lookY * 1.65f * dt;
            photoInput.moveForward += gp.moveY;
            photoInput.moveRight   += gp.moveX;
            photoInput.moveUp      += gp.vertical;
            photoInput.sprint       = photoInput.sprint || gp.sprint;
        }

        m_engine->updatePhotoCamera(dt, photoInput);
        m_render->render(*m_engine, physW, physH, defaultFramebufferObject(), /*forceSingleView=*/true);
        return;
    }

    // --- 3. NORMAL PLAYING MODE (SINGLE OR LOCAL SPLIT-SCREEN) ---
    // Any connected gamepad's Start/Menu button opens the pause menu
    for (int i = 0; i < GamepadInput::MAX_GAMEPADS; ++i) {
        if (pads[i].connected && pads[i].toggleMenu) {
            enterPauseMenu();
            m_render->render(*m_engine, physW, physH, defaultFramebufferObject(), false);
            return;
        }
    }

    // Dispatch discrete gamepad actions according to multiplayer input mapping
    const int activePlayers = m_engine->playerCount();
    for (int pi = 0; pi < activePlayers; ++pi) {
        const int padIdx = playerGamepadIndex(pi);
        if (padIdx >= 0 && padIdx < GamepadInput::MAX_GAMEPADS && pads[padIdx].connected) {
            handleGamepadWorldAction(pads[padIdx], pi, padIdx);
        }
    }

    // Build continuous inputs for P1 and (if active) P2
    std::array<EngineInput, DeepDiveEngine::MAX_PLAYERS> inputs{};

    const float mouseYaw   = m_pendingMouseYawDelta;
    const float mousePitch = m_pendingMousePitchDelta;
    m_pendingMouseYawDelta   = 0.0f;
    m_pendingMousePitchDelta = 0.0f;

    if (m_mpMode != MultiplayerMode::TwoGamepads) {
        auto& in0 = inputs[0];
        in0.yawDelta   = mouseYaw;
        in0.pitchDelta = mousePitch;
        if (m_pressedKeys.contains(Qt::Key_W))       in0.moveForward += 1.0f;
        if (m_pressedKeys.contains(Qt::Key_S))       in0.moveForward -= 1.0f;
        if (m_pressedKeys.contains(Qt::Key_D))       in0.moveRight   += 1.0f;
        if (m_pressedKeys.contains(Qt::Key_A))       in0.moveRight   -= 1.0f;
        if (m_pressedKeys.contains(Qt::Key_Space))   in0.moveUp      += 1.0f;
        if (m_pressedKeys.contains(Qt::Key_Control)) in0.moveUp      -= 1.0f;
        in0.sprint = m_pressedKeys.contains(Qt::Key_Shift);
    }

    for (int pi = 0; pi < activePlayers; ++pi) {
        const int padIdx = playerGamepadIndex(pi);
        if (padIdx >= 0 && padIdx < GamepadInput::MAX_GAMEPADS && pads[padIdx].connected) {
            const auto& gp = pads[padIdx];
            auto& in = inputs[pi];
            in.yawDelta    += gp.lookX * 2.15f * dt;
            in.pitchDelta  += gp.lookY * 1.65f * dt;
            in.moveForward += gp.moveY;
            in.moveRight   += gp.moveX;
            in.moveUp      += gp.vertical;
            in.sprint       = in.sprint || gp.sprint;
        }
    }

    // Step underwater & airborne simulation
    const auto stepEvents = m_engine->update(dt, inputs);

    // Individual tactile rumble feedback routed to each player's assigned gamepad
    for (int pi = 0; pi < activePlayers; ++pi) {
        const int padIdx = playerGamepadIndex(pi);
        if (padIdx < 0 || padIdx >= GamepadInput::MAX_GAMEPADS || !pads[padIdx].connected) {
            continue;
        }
        const auto& ev = stepEvents[pi];
        if (ev.breachedSurface) {
            const float s = std::clamp(ev.splashIntensity, 0.45f, 1.0f);
            m_gamepad.triggerRumbleFor(padIdx, 0.28f * s, 0.58f * s, 0.18f);
        } else if (ev.splashedDown) {
            const float s = std::clamp(ev.splashIntensity, 0.40f, 1.0f);
            m_gamepad.triggerRumbleFor(padIdx, 0.64f * s, 0.30f * s, 0.22f);
        } else if (ev.playerCollisionImpact && ev.collisionImpactSpeed > 1.8f) {
            const float intensity = std::clamp(ev.collisionImpactSpeed / 16.0f, 0.15f, 0.60f);
            m_gamepad.triggerRumbleFor(padIdx, intensity, intensity * 0.45f, 0.14f);
        }
    }

    // Shared dual-medium audio state across active players
    if (m_audioEngine) {
        float audioCamY = m_engine->cameraPosition(0).y();
        float audioSpeed = m_engine->cameraSpeed(0);
        bool audioAboveWater = m_engine->isCameraAboveWater(0);

        if (activePlayers > 1) {
            const bool p0Above = m_engine->isCameraAboveWater(0);
            const bool p1Above = m_engine->isCameraAboveWater(1);
            audioAboveWater = p0Above && p1Above;
            audioSpeed = std::max(m_engine->cameraSpeed(0), m_engine->cameraSpeed(1));
            if (audioAboveWater) {
                audioCamY = std::max(m_engine->cameraPosition(0).y(), m_engine->cameraPosition(1).y());
            } else if (!p0Above && !p1Above) {
                audioCamY = std::max(m_engine->cameraPosition(0).y(), m_engine->cameraPosition(1).y());
            } else {
                audioCamY = p0Above ? m_engine->cameraPosition(1).y() : m_engine->cameraPosition(0).y();
            }
        }

        m_audioEngine->updateState(audioCamY,
                                   audioSpeed,
                                   m_engine->audioBiomeIndex(),
                                   audioAboveWater,
                                   m_engine->timeScale());

        // Trigger diver regulator breathing audio if any active player is a submerged scuba diver
        int breathingDiver = -1;
        for (int pi = 0; pi < activePlayers; ++pi) {
            if (m_engine->isDiverCameraMode(pi) && !m_engine->isCameraAboveWater(pi)) {
                breathingDiver = pi;
                if (m_engine->diverAnimator(pi).isExhaling()) break;
            }
        }
        if (breathingDiver >= 0) {
            m_audioEngine->setDiverBreathing(true,
                                             m_engine->diverAnimator(breathingDiver).isExhaling(),
                                             m_engine->diverAnimator(breathingDiver).breathPhase());
        } else {
            m_audioEngine->setDiverBreathing(false, false, 0.0f);
        }

        bool anyBreach = false;
        bool anySplashDown = false;
        bool anyCamCross = false;
        bool camEnteredAir = false;
        float maxSplash = 0.0f;
        bool anyWhaleCall = false;

        for (int pi = 0; pi < activePlayers; ++pi) {
            const auto& ev = stepEvents[pi];
            if (ev.breachedSurface)      { anyBreach = true;     maxSplash = std::max(maxSplash, ev.splashIntensity); }
            if (ev.splashedDown)         { anySplashDown = true; maxSplash = std::max(maxSplash, ev.splashIntensity); }
            if (ev.cameraCrossedSurface) { anyCamCross = true;   camEnteredAir = camEnteredAir || ev.cameraEnteredAir; maxSplash = std::max(maxSplash, ev.splashIntensity); }
            if (ev.whaleCalled)          { anyWhaleCall = true; }
        }

        if (anyBreach) {
            m_audioEngine->triggerSplash(true, maxSplash);
        } else if (anySplashDown) {
            m_audioEngine->triggerSplash(false, maxSplash);
        } else if (anyCamCross) {
            m_audioEngine->triggerSplash(camEnteredAir, maxSplash * 0.65f);
        }

        if (anyWhaleCall) {
            m_audioEngine->triggerWhaleCall();
        }
    }

    // Render current engine state (single view or horizontal split-screen)
    m_render->render(*m_engine, physW, physH, defaultFramebufferObject(), false);

    if (m_hudVisible && m_hudLabel) {
        if (!m_hudLabel->isVisible()) {
            updateHudGeometry();
            m_hudLabel->show();
            m_lastHudUpdateNs = 0;
        }
        if (m_lastHudUpdateNs == 0 || (nowNs - m_lastHudUpdateNs) >= 100'000'000LL) {
            m_lastHudUpdateNs = nowNs;
            updateHudOverlay();
        }
    }
}

void DeepDiveWidget::keyPressEvent(QKeyEvent* event) {
    const int key = resolvePhysicalKey(event);

    if ((event->modifiers() & Qt::AltModifier) &&
        (key == Qt::Key_Return || key == Qt::Key_Enter)) {
        if (!event->isAutoRepeat()) {
            toggleFullscreen();
        }
        event->accept();
        return;
    }

    if (!m_worldReady || m_isLoading) {
        return;
    }

    // --- ESC handling across all modes ---
    if (key == Qt::Key_Escape) {
        if (!event->isAutoRepeat()) {
            if (m_appMode == AppMode::Playing) {
                enterPauseMenu();
            } else if (m_appMode == AppMode::PhotoMode) {
                exitPhotoModeToMenu();
            } else if (m_appMode == AppMode::PausedMenu && m_pauseMenu) {
                m_pauseMenu->handleBack();
            }
        }
        event->accept();
        return;
    }

    // --- Keyboard navigation inside Pause Menu ---
    if (m_appMode == AppMode::PausedMenu) {
        if (m_pauseMenu && !event->isAutoRepeat()) {
            if (key == Qt::Key_Up || key == Qt::Key_W) {
                m_pauseMenu->navigateVertical(-1);
            } else if (key == Qt::Key_Down || key == Qt::Key_S) {
                m_pauseMenu->navigateVertical(1);
            } else if (key == Qt::Key_Left || key == Qt::Key_A) {
                m_pauseMenu->navigateHorizontal(-1);
            } else if (key == Qt::Key_Right || key == Qt::Key_D || key == Qt::Key_Tab) {
                m_pauseMenu->navigateHorizontal(1);
            } else if (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Space) {
                m_pauseMenu->activateSelected();
            }
        }
        event->accept();
        return;
    }

    // --- Photo Mode hotkeys ---
    if (m_appMode == AppMode::PhotoMode) {
        m_pressedKeys.insert(key);
        if (!event->isAutoRepeat()) {
            const QString txt = event->text();
            const bool isUiToggle = (key == Qt::Key_QuoteLeft || key == Qt::Key_AsciiTilde ||
                                     txt == QLatin1String("`") || txt == QLatin1String("~") ||
                                     (!txt.isEmpty() && (txt[0] == QChar(0x0451) || txt[0] == QChar(0x0401))));
            if (isUiToggle && m_photoHintLabel) {
                m_photoHintVisible = !m_photoHintVisible;
                m_photoHintLabel->setVisible(m_photoHintVisible);
            } else if (key == Qt::Key_F12) {
                savePhotoScreenshot();
            }
        }
        event->accept();
        return;
    }

    m_pressedKeys.insert(key);

    if (key == Qt::Key_Plus || key == Qt::Key_Equal) {
        if (m_audioEngine) {
            m_audioEngine->adjustVolume(0.05f);
            m_lastHudUpdateNs = 0;
        }
        event->accept();
        return;
    }
    if (key == Qt::Key_Minus) {
        if (m_audioEngine) {
            m_audioEngine->adjustVolume(-0.05f);
            m_lastHudUpdateNs = 0;
        }
        event->accept();
        return;
    }

    if (event->isAutoRepeat()) {
        return;
    }

    const QString txt = event->text();
    const bool isHudToggle = (key == Qt::Key_QuoteLeft ||
                              key == Qt::Key_AsciiTilde ||
                              txt == QLatin1String("`") ||
                              txt == QLatin1String("~") ||
                              (!txt.isEmpty() && (txt[0] == QChar(0x0451) || txt[0] == QChar(0x0401))));
    if (isHudToggle) {
        setHudVisible(!m_hudVisible);
        return;
    }

    // Player 1 keyboard actions (disabled when both players use gamepads)
    if (m_mpMode != MultiplayerMode::TwoGamepads) {
        if (key == Qt::Key_C) {
            m_engine->cycleCameraMode(0);
            m_lastHudUpdateNs = 0;
            return;
        } else if (key == Qt::Key_Y) {
            if (m_engine->hasPlayerAvatar(0)) {
                m_engine->cycleThirdPersonView(0);
                m_lastHudUpdateNs = 0;
            }
            return;
        } else if (key == Qt::Key_H) {
            m_engine->toggleHeadlight(0);
            m_lastHudUpdateNs = 0;
            return;
        }
    }

    // Shared world & graphics hotkeys
    if (key == Qt::Key_B) {
        m_engine->cycleBiome();
        m_lastHudUpdateNs = 0;
    } else if (key == Qt::Key_R) {
        m_seed += 17u;
        startAsyncWorldLoad(m_seed, false);
    } else if (key == Qt::Key_P) {
        m_render->togglePostProcess();
        m_lastHudUpdateNs = 0;
    } else if (key == Qt::Key_L) {
        m_render->toggleShadows();
        m_lastHudUpdateNs = 0;
    } else if (key == Qt::Key_F) {
        m_render->toggleWireframe();
        m_lastHudUpdateNs = 0;
    } else if (key == Qt::Key_T) {
        m_render->toggleTessellation();
        m_lastHudUpdateNs = 0;
    } else if (key == Qt::Key_M) {
        if (m_audioEngine) {
            m_audioEngine->toggleMusicMute();
            m_lastHudUpdateNs = 0;
        }
    } else if (key == Qt::Key_K) {
        m_engine->summonWhaleNearPlayer(0);
        if (m_audioEngine) m_audioEngine->triggerWhaleCall();
    }
}

void DeepDiveWidget::keyReleaseEvent(QKeyEvent* event) {
    if (event->isAutoRepeat()) {
        return;
    }
    m_pressedKeys.remove(resolvePhysicalKey(event));
}

void DeepDiveWidget::mousePressEvent(QMouseEvent* event) {
    QOpenGLWidget::mousePressEvent(event);
}

void DeepDiveWidget::mouseMoveEvent(QMouseEvent* event) {
    if (!m_worldReady || m_isLoading || m_appMode == AppMode::PausedMenu || !shouldCaptureMouse()) return;
    if (!m_mouseCaptured) {
        if (!m_userReleasedMouse && isActiveWindow()) {
            setMouseCapture(true);
        }
        return;
    }

#ifdef Q_OS_MACOS
    Q_UNUSED(event);
    return;
#else
    const QPoint center(width() / 2, height() / 2);
    const QPoint delta = event->pos() - center;

    if (m_skipNextMouseDelta) {
        m_skipNextMouseDelta = false;
        if (!delta.isNull()) {
            QCursor::setPos(mapToGlobal(center));
        }
        return;
    }

    if (delta.isNull()) return;

    m_pendingMouseYawDelta += delta.x() * 0.0028f;
    m_pendingMousePitchDelta -= delta.y() * 0.0028f;

    QCursor::setPos(mapToGlobal(center));
#endif
}

void DeepDiveWidget::mouseReleaseEvent(QMouseEvent* event) {
    QOpenGLWidget::mouseReleaseEvent(event);
}

void DeepDiveWidget::focusInEvent(QFocusEvent* event) {
    QOpenGLWidget::focusInEvent(event);
    if (m_worldReady && !m_isLoading && shouldCaptureMouse() && !m_userReleasedMouse) {
        setMouseCapture(true);
    }
}

void DeepDiveWidget::focusOutEvent(QFocusEvent* event) {
    QOpenGLWidget::focusOutEvent(event);
    m_pressedKeys.clear();
    m_pendingMouseYawDelta = 0.0f;
    m_pendingMousePitchDelta = 0.0f;
    if (m_worldReady && !m_isLoading && m_appMode != AppMode::PausedMenu) {
        enterPauseMenu();
    } else {
        setMouseCapture(false);
    }
}
