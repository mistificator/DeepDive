#pragma once
#include <QWidget>
#include <vector>

class QLabel;
class QPushButton;
class QStackedWidget;
class ControlsDiagramWidget;

class PauseMenuOverlay : public QWidget {
    Q_OBJECT
public:
    explicit PauseMenuOverlay(QWidget* parent = nullptr);

    void openMainMenu();
    void refreshLogo(qreal dpr);

    void setMultiplayerMode(int mode);
    void setGamepadStatus(int connectedCount, bool pad0XInput, bool pad1XInput);

    bool isControlsPage() const;
    bool isMultiplayerPage() const;

    void navigateVertical(int delta);
    void navigateHorizontal(int delta);
    void activateSelected();
    void handleBack();

signals:
    void resumeRequested();
    void photoModeRequested();
    void multiplayerModeRequested(int mode);
    void reunitePlayersRequested();
    void exitRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void setSelectedMenuIndex(int index);
    void setSelectedMpIndex(int index);
    void setControlsTab(int tabIndex);
    void showMainPage();
    void showControlsPage();
    void showMultiplayerPage();
    void refreshMultiplayerUi();

    QLabel*                   m_logoIconLabel = nullptr;
    QStackedWidget*           m_stack         = nullptr;
    std::vector<QPushButton*> m_menuButtons;
    int                       m_selectedIndex = 0;

    // Controls page (index 1)
    QPushButton*              m_tabKeyboardBtn = nullptr;
    QPushButton*              m_tabGamepadBtn  = nullptr;
    QPushButton*              m_backBtn        = nullptr;
    ControlsDiagramWidget*    m_diagram        = nullptr;
    int                       m_controlsTab    = 0;

    // Multiplayer page (index 2)
    QLabel*                   m_mpStatusLabel   = nullptr;
    std::vector<QPushButton*> m_mpButtons;
    int                       m_mpSelectedIndex = 0;
    int                       m_mpMode          = 0;
    int                       m_gpCount         = -1;
    bool                      m_gp0XInput       = false;
    bool                      m_gp1XInput       = false;
};
