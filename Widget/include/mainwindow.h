#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <memory>

class QLineEdit;
class QLabel;
class QPushButton;
class QComboBox;
class QTimer;
class VideoPanel;
class IEncoderClient;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

private slots:
    void onConnectEncoder();
    void onStartPreview();
    void onStopPreview();
    void onDisconnect();
    void onScreenshot();
    void onVideoSizeChanged(int percent);

    // 定时从旧版后端取最新帧并显示到 VideoPanel
    void onFrameTimer();

    void onLoginFinished(bool ok, const QString &message);
    void onLogoutFinished(bool ok, const QString &message);
    void onPreviewFinished(bool ok, const QString &message);

private:
    void setupUi();
    void applyStyle();
    void setStatusMessage(const QString &message);
    void updateButtonStates();
    void applyConnectedUi(bool connected);
    void recreateEncoderBackend();
    bool isOldBackend() const;

    QLineEdit *m_ipEdit = nullptr;
    QLineEdit *m_portEdit = nullptr;
    QLineEdit *m_userEdit = nullptr;
    QLineEdit *m_passwordEdit = nullptr;
    QLineEdit *m_channel1Edit = nullptr;
    QLineEdit *m_channel2Edit = nullptr;
    QComboBox *m_structureCombo = nullptr;

    QPushButton *m_btnConnect = nullptr;
    QPushButton *m_btnStartPreview = nullptr;
    QPushButton *m_btnStopPreview = nullptr;
    QPushButton *m_btnDisconnect = nullptr;
    QPushButton *m_btnScreenshot = nullptr;

    QLabel *m_statusLabel = nullptr;

    VideoPanel *m_panel1 = nullptr;
    VideoPanel *m_panel2 = nullptr;

    QTimer *m_frameTimer = nullptr; // 旧版结构取帧定时器（约 30fps）

    std::unique_ptr<IEncoderClient> m_encoder;
    bool m_previewing = false;
};

#endif // MAINWINDOW_H