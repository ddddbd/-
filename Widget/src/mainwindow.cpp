#include "mainwindow.h"
#include "videopanel.h"
#include "hikencoderclient.h"
#include "hikencoderclientold.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QPushButton>
#include <QSizePolicy>
#include <QCoreApplication>
#include <QTimer>
#include <QVBoxLayout>

#include <memory>
#include <string>

namespace {

QString fromUtf8(const std::string &text)
{
    return QString::fromUtf8(text.data(), static_cast<int>(text.size()));
}

std::string toLocalStdString(const QString &text)
{
    const QByteArray bytes = text.toLocal8Bit();
    return std::string(bytes.constData(), static_cast<size_t>(bytes.size()));
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setupUi();
    recreateEncoderBackend();
    applyStyle();
    updateButtonStates();

    setWindowTitle(QStringLiteral("编码器预览客户端"));
    resize(980, 780);
    setMinimumSize(1820, 1000);
}

MainWindow::~MainWindow() = default;
void MainWindow::setupUi()
{
    auto *central = new QWidget(this);
    setCentralWidget(central);

    auto *mainLayout = new QVBoxLayout(central);
    mainLayout->setContentsMargins(12, 10, 12, 12);
    mainLayout->setSpacing(10);

    // ---------- 编码器配置（紧凑两列） ----------
    auto *configGroup = new QGroupBox(QStringLiteral("编码器配置"), central);
    auto *configLayout = new QVBoxLayout(configGroup);
    configLayout->setContentsMargins(12, 14, 12, 10);
    configLayout->setSpacing(8);

    auto *formGrid = new QGridLayout;
    formGrid->setHorizontalSpacing(12);
    formGrid->setVerticalSpacing(8);
    formGrid->setColumnStretch(1, 1);
    formGrid->setColumnStretch(3, 1);

    auto makeLabel = [](const QString &text) {
        auto *label = new QLabel(text);
        label->setFixedWidth(52);
        return label;
    };

    m_ipEdit = new QLineEdit(QStringLiteral("192.168.1.64"));
    m_portEdit = new QLineEdit(QStringLiteral("8000"));
    m_userEdit = new QLineEdit(QStringLiteral("admin"));
    m_passwordEdit = new QLineEdit(QStringLiteral("12345678"));
    m_passwordEdit->setEchoMode(QLineEdit::Password);
    m_portEdit->setMaximumWidth(120);

    formGrid->addWidget(makeLabel(QStringLiteral("IP地址")), 0, 0);
    formGrid->addWidget(m_ipEdit, 0, 1);
    formGrid->addWidget(makeLabel(QStringLiteral("端口")), 0, 2);
    formGrid->addWidget(m_portEdit, 0, 3);

    formGrid->addWidget(makeLabel(QStringLiteral("用户名")), 1, 0);
    formGrid->addWidget(m_userEdit, 1, 1);
    formGrid->addWidget(makeLabel(QStringLiteral("密码")), 1, 2);
    formGrid->addWidget(m_passwordEdit, 1, 3);

    configLayout->addLayout(formGrid);

    auto *channelRow = new QHBoxLayout;
    channelRow->setSpacing(8);
    channelRow->addWidget(new QLabel(QStringLiteral("通道1:")));
    m_channel1Edit = new QLineEdit(QStringLiteral("1"));
    m_channel1Edit->setFixedWidth(48);
    m_channel1Edit->setAlignment(Qt::AlignCenter);
    channelRow->addWidget(m_channel1Edit);
    channelRow->addSpacing(16);
    channelRow->addWidget(new QLabel(QStringLiteral("通道2:")));
    m_channel2Edit = new QLineEdit(QStringLiteral("2"));
    m_channel2Edit->setFixedWidth(48);
    m_channel2Edit->setAlignment(Qt::AlignCenter);
    channelRow->addWidget(m_channel2Edit);
    channelRow->addSpacing(16);
    channelRow->addWidget(new QLabel(QStringLiteral("通讯结构:")));
    m_structureCombo = new QComboBox;
    m_structureCombo->addItem(QStringLiteral("选项1 - 新版结构"), 0);
    m_structureCombo->addItem(QStringLiteral("选项2 - 旧版结构"), 1);
    m_structureCombo->setCurrentIndex(0);
    m_structureCombo->setMinimumWidth(160);
    channelRow->addWidget(m_structureCombo);
    channelRow->addStretch();
    configLayout->addLayout(channelRow);

    auto *btnRow = new QHBoxLayout;
    btnRow->setSpacing(8);
    m_btnConnect = new QPushButton(QStringLiteral("连接编码器"));
    m_btnStartPreview = new QPushButton(QStringLiteral("开始预览"));
    m_btnStopPreview = new QPushButton(QStringLiteral("停止预览"));
    m_btnDisconnect = new QPushButton(QStringLiteral("断开连接"));
    m_btnScreenshot = new QPushButton(QStringLiteral("截图"));

    for (auto *btn : {m_btnConnect, m_btnStartPreview, m_btnStopPreview,
                      m_btnDisconnect, m_btnScreenshot}) {
        btn->setMinimumHeight(30);
        btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        btn->setCursor(Qt::PointingHandCursor);
        btnRow->addWidget(btn);
    }
    configLayout->addLayout(btnRow);
    mainLayout->addWidget(configGroup, 0);

    // ---------- 状态信息 ----------
    auto *statusGroup = new QGroupBox(QStringLiteral("状态信息"), central);
    auto *statusLayout = new QVBoxLayout(statusGroup);
    statusLayout->setContentsMargins(10, 12, 10, 8);

    m_statusLabel = new QLabel(QStringLiteral("编码器未连接"), statusGroup);
    m_statusLabel->setAlignment(Qt::AlignCenter);
    m_statusLabel->setFixedHeight(36);
    m_statusLabel->setObjectName(QStringLiteral("statusDisplay"));
    statusLayout->addWidget(m_statusLabel);
    mainLayout->addWidget(statusGroup, 0);

    // ---------- 双通道视频 ----------
    auto *channelRow1 = new QHBoxLayout;
    m_panel1 = new VideoPanel(1, QColor(QStringLiteral("#2f80ed")), central);
    m_panel2 = new VideoPanel(2, QColor(QStringLiteral("#e74c3c")), central);
    channelRow1->addWidget(m_panel1, 1);
    channelRow1->addWidget(m_panel2, 1);
    mainLayout->addLayout(channelRow1, 1);

    // 旧版结构取帧定时器：约 30fps，只在旧版预览时启动
    m_frameTimer = new QTimer(this);
    m_frameTimer->setInterval(33); // 33 ms ≈ 30 fps
    connect(m_frameTimer, &QTimer::timeout, this, &MainWindow::onFrameTimer);

    connect(m_btnConnect, &QPushButton::clicked, this, &MainWindow::onConnectEncoder);
    connect(m_btnStartPreview, &QPushButton::clicked, this, &MainWindow::onStartPreview);
    connect(m_btnStopPreview, &QPushButton::clicked, this, &MainWindow::onStopPreview);
    connect(m_btnDisconnect, &QPushButton::clicked, this, &MainWindow::onDisconnect);
    connect(m_btnScreenshot, &QPushButton::clicked, this, &MainWindow::onScreenshot);
    // 信号有重载时，QOverload<参数类型>::of(&类::信号) 用来告诉编译器选哪一个；这里选的是“下标变化、带 int”的那个。
    connect(m_structureCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int) {
                if (m_encoder && (m_encoder->isConnected() || m_encoder->isBusy())) {
                    return;
                }
                recreateEncoderBackend();
                setStatusMessage(m_structureCombo->currentData().toInt() == 0
                                     ? QStringLiteral("已切换到新版结构后端")
                                     : QStringLiteral("已切换到旧版结构后端"));
                updateButtonStates();
            });

    // 缩放/窗口变化时，把目标尺寸同步给后端（旧版结构下 OpenCV 按此尺寸缩放）
    connect(m_panel1, &VideoPanel::zoomChanged, this, &MainWindow::onVideoSizeChanged);
    connect(m_panel2, &VideoPanel::zoomChanged, this, &MainWindow::onVideoSizeChanged);
}

void MainWindow::applyStyle()
{
    setStyleSheet(QStringLiteral(
        "QMainWindow {"
        "  background-color: #1a1d21;"
        "}"
        "QWidget#centralWidget, QWidget {"
        "  background-color: #1a1d21;"
        "  color: #e8eaed;"
        "  font-family: 'Microsoft YaHei UI';"
        "  font-size: 13px;"
        "}"
        "QGroupBox {"
        "  background-color: #22262b;"
        "  border: 1px solid #3d8ec9;"
        "  border-radius: 6px;"
        "  margin-top: 10px;"
        "  font-weight: bold;"
        "  color: #6cb6e8;"
        "}"
        "QGroupBox::title {"
        "  subcontrol-origin: margin;"
        "  subcontrol-position: top left;"
        "  left: 12px;"
        "  padding: 0 6px;"
        "}"
        "QLabel {"
        "  color: #d7dbe0;"
        "  background: transparent;"
        "  border: none;"
        "}"
        "QComboBox {"
        "  background-color: #121417;"
        "  color: #ffffff;"
        "  border: 1px solid #3a7ca5;"
        "  border-radius: 4px;"
        "  padding: 4px 8px;"
        "  min-height: 24px;"
        "}"
        "QComboBox::drop-down {"
        "  border: none;"
        "  width: 20px;"
        "}"
        "QComboBox QAbstractItemView {"
        "  background-color: #121417;"
        "  color: #ffffff;"
        "  selection-background-color: #2f80ed;"
        "}"
        "QLineEdit {"
        "  background-color: #121417;"
        "  color: #ffffff;"
        "  border: 1px solid #3a7ca5;"
        "  border-radius: 4px;"
        "  padding: 5px 8px;"
        "  min-height: 18px;"
        "  selection-background-color: #2f80ed;"
        "}"
        "QLineEdit:focus {"
        "  border: 1px solid #5dade2;"
        "}"
        "QLineEdit:disabled {"
        "  color: #888;"
        "  background-color: #1c1f23;"
        "}"
        "QPushButton {"
        "  background-color: #f2f4f7;"
        "  color: #1a1a1a;"
        "  border: 1px solid #c5c9d0;"
        "  border-radius: 4px;"
        "  padding: 5px 10px;"
        "  font-weight: normal;"
        "}"
        "QPushButton:hover {"
        "  background-color: #ffffff;"
        "  border-color: #9aa3ad;"
        "}"
        "QPushButton:pressed {"
        "  background-color: #d7dbe2;"
        "}"
        "QPushButton:disabled {"
        "  background-color: #6b7078;"
        "  color: #3a3d42;"
        "  border-color: #5a5f66;"
        "}"
        "#statusDisplay {"
        "  background-color: #121417;"
        "  border: 1px solid #3a7ca5;"
        "  border-radius: 4px;"
        "  color: #e8eaed;"
        "  font-size: 13px;"
        "  font-weight: normal;"
        "}"
    ));
}
bool MainWindow::isOldBackend() const
{
    return m_structureCombo && m_structureCombo->currentData().toInt() == 1;
}

void MainWindow::recreateEncoderBackend()
{
    const int mode = m_structureCombo
                         ? m_structureCombo->currentData().toInt()
                         : 0;
    if (mode == 0) {
        m_encoder = std::make_unique<HikEncoderClient>();
    } else {
        m_encoder = std::make_unique<HikEncoderClientOld>();
    }

    // 同步视频面板显示模式：新版由 SDK 直接画 HWND；旧版由前端取帧显示
    const bool old = (mode == 1);
    m_panel1->setUseNativeRendering(!old);
    m_panel2->setUseNativeRendering(!old);
}
void MainWindow::setStatusMessage(const QString &message)
{
    m_statusLabel->setText(message);
}

void MainWindow::updateButtonStates()
{
    const bool connected = m_encoder->isConnected();
    const bool busy = m_encoder->isBusy();

    m_btnConnect->setEnabled(!connected && !busy);
    m_btnDisconnect->setEnabled(connected && !busy);
    m_btnStartPreview->setEnabled(connected && !m_previewing && !busy);
    m_btnStopPreview->setEnabled(connected && m_previewing && !busy);
    m_btnScreenshot->setEnabled(connected && m_previewing && !busy);

    m_ipEdit->setEnabled(!connected && !busy);
    m_portEdit->setEnabled(!connected && !busy);
    m_userEdit->setEnabled(!connected && !busy);
    m_passwordEdit->setEnabled(!connected && !busy);
    m_channel1Edit->setEnabled(!connected && !busy);
    m_channel2Edit->setEnabled(!connected && !busy);
    // 预览进行中不允许切换结构，避免中途改模式
    m_structureCombo->setEnabled(!connected && !busy);
}

void MainWindow::applyConnectedUi(bool connected)
{
    if (connected) {
        m_panel1->setStatusText(QStringLiteral("已连接"));
        m_panel2->setStatusText(QStringLiteral("已连接"));
    } else {
        m_previewing = false;
        m_panel1->setStatusText(QStringLiteral("等待连接"));
        m_panel2->setStatusText(QStringLiteral("等待连接"));
    }
    updateButtonStates();
}

void MainWindow::onConnectEncoder()
{
    IEncoderClient::LoginParam param;
    param.ip = toLocalStdString(m_ipEdit->text().trimmed());
    param.port = m_portEdit->text().trimmed().toInt();
    param.username = toLocalStdString(m_userEdit->text().trimmed());
    param.password = toLocalStdString(m_passwordEdit->text());
    param.channel1 = m_channel1Edit->text().trimmed().toInt();
    param.channel2 = m_channel2Edit->text().trimmed().toInt();

    setStatusMessage(QStringLiteral("正在连接 %1:%2 ...")
                         .arg(m_ipEdit->text().trimmed())
                         .arg(param.port));
    updateButtonStates();

    // 登录在后端工作线程执行；回调也在工作线程，这里切回 UI 线程刷新界面, // ★ 仍在工作线程
    m_encoder->loginAsync(param, [this](bool ok, const std::string &message) {
        const QString msg = fromUtf8(message);
        QMetaObject::invokeMethod(this, [this, ok, msg]() {      // 只是把事件邮寄到主线程，立刻返回
            onLoginFinished(ok, msg);
        }, Qt::QueuedConnection);
    });
}

void MainWindow::onLoginFinished(bool ok, const QString &message)
{
    setStatusMessage(message);
    if (!ok) {
        QMessageBox::warning(this, QStringLiteral("连接失败"), message);
        applyConnectedUi(false);
        return;
    }
    applyConnectedUi(true);
}

void MainWindow::onStartPreview()
{
    // 主线程先创建原生窗口，再把 HWND 交给后端工作线程
    m_panel1->prepareNativeSurface();
    m_panel2->prepareNativeSurface();
    m_panel1->setPreviewActive(true);
    m_panel2->setPreviewActive(true);

    // 打包两路 HWND 与各自独立的目标尺寸
    IEncoderClient::PreviewWindows windows;
    windows.channel1.hwnd = reinterpret_cast<void *>(m_panel1->videoSurface()->winId());
    windows.channel2.hwnd = reinterpret_cast<void *>(m_panel2->videoSurface()->winId());
    const QSize s1 = m_panel1->displaySize();
    const QSize s2 = m_panel2->displaySize();
    windows.channel1.width = s1.width();
    windows.channel1.height = s1.height();
    windows.channel2.width = s2.width();
    windows.channel2.height = s2.height();

    setStatusMessage(QStringLiteral("正在启动预览..."));
    updateButtonStates();
    m_encoder->startPreviewAsync(windows, [this](bool ok, const std::string &message) {
        const QString msg = fromUtf8(message);
        QMetaObject::invokeMethod(this, [this, ok, msg]() {
            onPreviewFinished(ok, msg);
        }, Qt::QueuedConnection);
    });
}

void MainWindow::onStopPreview()
{
    setStatusMessage(QStringLiteral("正在停止预览..."));
    updateButtonStates();
    m_encoder->stopPreviewAsync([this](bool ok, const std::string &message) {
        const QString msg = fromUtf8(message);
        QMetaObject::invokeMethod(this, [this, ok, msg]() {
            Q_UNUSED(ok);
            m_previewing = false;
            m_frameTimer->stop();
            m_panel1->setPreviewActive(false);
            m_panel2->setPreviewActive(false);
            m_panel1->clearFrame();
            m_panel2->clearFrame();
            setStatusMessage(msg);
            if (m_encoder->isConnected()) {
                m_panel1->setStatusText(QStringLiteral("已连接"));
                m_panel2->setStatusText(QStringLiteral("已连接"));
            }
            updateButtonStates();
        }, Qt::QueuedConnection);
    });
}

void MainWindow::onPreviewFinished(bool ok, const QString &message)
{
    setStatusMessage(message);
    if (ok) {
        m_previewing = true;
        m_panel1->setStatusText(QStringLiteral("预览中"));
        m_panel2->setStatusText(QStringLiteral("预览中"));

        // 旧版结构：前端自己取帧显示，启动定时器
        if (isOldBackend()) {
            m_frameTimer->start();
        }
    } else {
        m_previewing = false;
        m_panel1->setPreviewActive(false);
        m_panel2->setPreviewActive(false);
        m_frameTimer->stop();
        m_panel1->clearFrame();
        m_panel2->clearFrame();
        QMessageBox::warning(this, QStringLiteral("预览失败"), message);
    }
    updateButtonStates();
}

void MainWindow::onDisconnect()
{
    m_previewing = false;
    setStatusMessage(QStringLiteral("正在断开连接..."));
    updateButtonStates();

    m_encoder->logoutAsync([this](bool ok, const std::string &message) {
        const QString msg = fromUtf8(message);
        QMetaObject::invokeMethod(this, [this, ok, msg]() {
            onLogoutFinished(ok, msg);
        }, Qt::QueuedConnection);
    });
}

void MainWindow::onLogoutFinished(bool ok, const QString &message)
{
    Q_UNUSED(ok);
    setStatusMessage(message);
    m_previewing = false;
    m_frameTimer->stop();
    m_panel1->setPreviewActive(false);
    m_panel2->setPreviewActive(false);
    m_panel1->clearFrame();
    m_panel2->clearFrame();
    m_panel1->resetZoom();
    m_panel2->resetZoom();
    applyConnectedUi(false);
}
void MainWindow::onFrameTimer()
{
    // 只有旧版结构才需要从前端主动取帧；新版由 SDK 自己画窗口
    if (!m_previewing || !m_encoder) {
        return;
    }
    auto *oldClient = dynamic_cast<HikEncoderClientOld *>(m_encoder.get());
    if (!oldClient) {
        return;
    }

    // 取通道 0 / 1 的最新一帧 RGB 图像并显示
    StreamDecodeChannel::DecodedFrame frame;
    if (oldClient->takeLatestFrame(0, frame)) {
        const QImage image(frame.data.data(),
                           frame.width,
                           frame.height,
                           frame.width * 3,        // RGB888 每行 3 字节/像素
                           QImage::Format_RGB888);
        m_panel1->setFrame(image);
    }
    if (oldClient->takeLatestFrame(1, frame)) {
        const QImage image(frame.data.data(),
                           frame.width,
                           frame.height,
                           frame.width * 3,
                           QImage::Format_RGB888);
        m_panel2->setFrame(image);
    }
}

void MainWindow::onScreenshot()
{
    if (!m_encoder || !m_encoder->isConnected()) {
        QMessageBox::warning(this, QStringLiteral("截图"), QStringLiteral("未连接编码器，无法截图"));
        return;
    }

    const QString saveDir = QCoreApplication::applicationDirPath()
                            + QStringLiteral("/Photos");
    QDir dir;
    if (!dir.exists(saveDir) && !dir.mkpath(saveDir)) {
        QMessageBox::warning(this, QStringLiteral("截图"),
                             QStringLiteral("无法创建保存目录：%1").arg(saveDir));
        return;
    }

    const QString timestamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_hhmmss"));
    const QString fileName1 = QStringLiteral("%1/通道1_%2.jpg").arg(saveDir).arg(timestamp);
    const QString fileName2 = QStringLiteral("%1/通道2_%2.jpg").arg(saveDir).arg(timestamp);
    setStatusMessage(QStringLiteral("正在截图..."));

    auto pending = std::make_shared<int>(2);
    auto savedFiles = std::make_shared<QStringList>();
    auto errorMsgs = std::make_shared<QStringList>();

    auto onDone = [this, pending, savedFiles, errorMsgs](const IEncoderClient::JpegCaptureResult &result) {
        QMetaObject::invokeMethod(this, [this, result, pending, savedFiles, errorMsgs]() {
            if (result.success) {
                savedFiles->append(QString::fromLocal8Bit(result.filename.data(),
                                                          static_cast<int>(result.filename.size())));
            } else {
                errorMsgs->append(fromUtf8(result.message));
            }

            if (--(*pending) == 0) {
                if (savedFiles->isEmpty()) {
                    const QString detail = errorMsgs->isEmpty()
                                               ? QStringLiteral("截图失败")
                                               : errorMsgs->join(QStringLiteral("\n"));
                    setStatusMessage(QStringLiteral("截图失败"));
                    QMessageBox::warning(this, QStringLiteral("截图"), detail);
                } else {
                    setStatusMessage(QStringLiteral("截图已保存: %1").arg(savedFiles->join(QStringLiteral(", "))));
                    QMessageBox::information(this, QStringLiteral("截图"),
                                             QStringLiteral("已保存到:\n%1")
                                                 .arg(savedFiles->join(QStringLiteral("\n"))));
                }
            }
        }, Qt::QueuedConnection);
    };

    // 后端按 XuShiHiKEncoder::captureJPEG 的方式直接写文件
    m_encoder->captureJpegAsync(0, toLocalStdString(fileName1), onDone);
    m_encoder->captureJpegAsync(1, toLocalStdString(fileName2), onDone);
}

void MainWindow::onVideoSizeChanged(int /*percent*/)
{
    // 缩放按钮或窗口尺寸变化时，把该通道的目标尺寸同步给后端。
    // 旧版：OpenCV 按 displaySize()（窗口 × 缩放%）输出；新版：空实现，无影响。
    if (!m_encoder || !m_encoder->isPreviewing()) {
        return;
    }

    auto *oldClient = dynamic_cast<HikEncoderClientOld *>(m_encoder.get());
    if (!oldClient) {
        return;
    }

    auto *panel = qobject_cast<VideoPanel *>(sender());
    if (panel == m_panel1) {
        const QSize s = m_panel1->displaySize();
        oldClient->setOutputSize(0, s.width(), s.height());
    } else if (panel == m_panel2) {
        const QSize s = m_panel2->displaySize();
        oldClient->setOutputSize(1, s.width(), s.height());
    } else {
        const QSize s1 = m_panel1->displaySize();
        const QSize s2 = m_panel2->displaySize();
        oldClient->setOutputSize(0, s1.width(), s1.height());
        oldClient->setOutputSize(1, s2.width(), s2.height());
    }
}
