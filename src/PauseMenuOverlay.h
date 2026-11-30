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

    bool isControlsPage() const;

    void navigateVertical(int delta);
    void navigateHorizontal(int delta);
    void activateSelected();
    void handleBack();

signals:
    void resumeRequested();
    void photoModeRequested();
    void exitRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void setSelectedMenuIndex(int index);
    void setControlsTab(int tabIndex);
    void showMainPage();
    void showControlsPage();

    QLabel*                   m_logoIconLabel = nullptr;
    QStackedWidget*           m_stack         = nullptr;
    std::vector<QPushButton*> m_menuButtons;
    int                       m_selectedIndex = 0;

    QPushButton*              m_tabKeyboardBtn = nullptr;
    QPushButton*              m_tabGamepadBtn  = nullptr;
    QPushButton*              m_backBtn        = nullptr;
    ControlsDiagramWidget*    m_diagram        = nullptr;
    int                       m_controlsTab    = 0;
};
