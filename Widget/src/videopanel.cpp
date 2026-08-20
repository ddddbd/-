#include "videopanel.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QResizeEvent>
#include <QSizePolicy>
#include <QVBoxLayout>

VideoPanel::VideoPanel(int channel, const QColor &accentColor, QWidget *parent)
    : QWidget(parent)
    , m_channel(channel)
    , m_zoomPercent(100)
    , m_accentColor(accentColor)
{
    setObjectName(QStringLiteral("videoPanel%1").arg(channel));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *header = new QWidget(this);
    header->setFixedHeight(34);
    header->setObjectName(QStringLiteral("videoHeader"));
    header->setStyleSheet(
        QStringLiteral("#videoHeader { background-color: %1; }").arg(accentColor.name()));

    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(10, 0, 8, 0);
    headerLayout->setSpacing(8);

    m_titleLabel = new QLabel(QStringLiteral("通道%1 - 等待连接").arg(channel), header);
    m_titleLabel->setStyleSheet(
        QStringLiteral("QLabel { color: white; font-weight: bold; font-size: 13px; background: transparent; border: none; }"));

    m_zoomLabel = new QLabel(QStringLiteral("缩放: 100%"), header);
    m_zoomLabel->setStyleSheet(
        QStringLiteral("QLabel { color: #f0f0f0; font-size: 12px; background: transparent; border: none; }"));

    auto makeToolBtn = [header](const QString &text) {
        auto *btn = new QPushButton(text, header);
        btn->setFixedSize(52, 24);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setStyleSheet(
            QStringLiteral("QPushButton {"
                           "  background-color: rgba(255,255,255,0.92);"
                           "  color: #222;"
                           "  border: none;"
                           "  border-radius: 3px;"
                           "  font-size: 12px;"
                           "  padding: 0;"
                           "}"
                           "QPushButton:hover { background-color: #ffffff; }"
                           "QPushButton:pressed { background-color: #d8d8d8; }"));
        return btn;
    };

    m_btnZoomIn = makeToolBtn(QStringLiteral("放大"));
    m_btnZoomOut = makeToolBtn(QStringLiteral("缩小"));
    m_btnZoomReset = makeToolBtn(QStringLiteral("重置"));

    headerLayout->addWidget(m_titleLabel, 1);
    headerLayout->addWidget(m_zoomLabel);
    headerLayout->addWidget(m_btnZoomIn);
    headerLayout->addWidget(m_btnZoomOut);
    headerLayout->addWidget(m_btnZoomReset);

    // 黑底容器：新版用它裁切放大后的 SDK 窗口；旧版用它显示 QLabel 帧
    m_videoWidget = new QWidget(this);
    m_videoWidget->setMinimumHeight(400);
    m_videoWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_videoWidget->setStyleSheet(
        QStringLiteral("QWidget {"
                       "  background-color: #000000;"
                       "  border: 1px solid %1;"
                       "  border-top: none;"
                       "}")
            .arg(accentColor.name()));
    m_videoWidget->setAttribute(Qt::WA_NativeWindow, true);

    // 海康 SDK 只认这个子窗口的 HWND；缩放时改变它的几何，由父窗口裁切
    m_sdkSurface = new QWidget(m_videoWidget);
    m_sdkSurface->setAttribute(Qt::WA_NativeWindow, true);
    m_sdkSurface->setStyleSheet(QStringLiteral("background-color: #000000; border: none;"));

    m_placeholderLabel = new QLabel(m_videoWidget);
    m_placeholderLabel->setAlignment(Qt::AlignCenter);
    m_placeholderLabel->setText(QStringLiteral("通道%1视频显示区域\n等待视频流...").arg(channel));
    m_placeholderLabel->setStyleSheet(
        QStringLiteral("QLabel { color: #9a9a9a; font-size: 14px; background: transparent; border: none; }"));
    m_placeholderLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_placeholderLabel->raise();

    root->addWidget(header);
    root->addWidget(m_videoWidget, 1);

    connect(m_btnZoomIn, &QPushButton::clicked, this, &VideoPanel::zoomIn);
    connect(m_btnZoomOut, &QPushButton::clicked, this, &VideoPanel::zoomOut);
    connect(m_btnZoomReset, &QPushButton::clicked, this, &VideoPanel::resetZoom);
}

QWidget *VideoPanel::videoSurface() const
{
    return m_sdkSurface;
}

void VideoPanel::prepareNativeSurface()
{
    // SDK 不认 Qt 的 QWidget，只认系统窗口句柄。窗口创建属于 UI，所以放在主线程做。
    m_videoWidget->setAttribute(Qt::WA_NativeWindow, true);
    m_videoWidget->winId();
    m_sdkSurface->setAttribute(Qt::WA_NativeWindow, true);
    m_sdkSurface->winId();
    applyNativeZoom();
    m_videoWidget->update();
}

void VideoPanel::setPreviewActive(bool active)
{
    if (m_useNativeRendering) {
        m_placeholderLabel->setVisible(!active);
        m_sdkSurface->setVisible(true);
        applyNativeZoom();
    }

    if (!active) {
        clearFrame();
    }
    m_placeholderLabel->setGeometry(m_videoWidget->contentsRect());
}

void VideoPanel::setUseNativeRendering(bool native)
{
    m_useNativeRendering = native;
    m_sdkSurface->setVisible(native);
    if (!native) {
        m_placeholderLabel->setVisible(true);
    }
    applyNativeZoom();
}

void VideoPanel::setFrame(const QImage &image)
{
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
        return;
    }
    // 深度拷贝一份，避免 QImage 引用的外部 vector 在解码线程被释放后失效
    m_currentFrame = image.copy();
    refreshFrameDisplay();
}

void VideoPanel::clearFrame()
{
    m_currentFrame = QImage();
    refreshFrameDisplay();
}

void VideoPanel::refreshFrameDisplay()
{
    if (m_currentFrame.isNull()) {
        m_placeholderLabel->setPixmap(QPixmap());
        m_placeholderLabel->setText(
            QStringLiteral("通道%1视频显示区域\n等待视频流...").arg(m_channel));
        m_placeholderLabel->setAlignment(Qt::AlignCenter);
        return;
    }

    m_placeholderLabel->setText(QString());
    const QSize view = m_videoWidget->size();
    if (view.width() <= 0 || view.height() <= 0) {
        return;
    }

    QPixmap pix = QPixmap::fromImage(m_currentFrame);

    if (m_zoomPercent > 100) {
        // 放大：先把画面放到「窗口 × 缩放」，再从中心裁出窗口大小（数字变焦）
        const QSize target(view.width() * m_zoomPercent / 100,
                           view.height() * m_zoomPercent / 100);
        pix = pix.scaled(target, Qt::KeepAspectRatioByExpanding, Qt::FastTransformation);
        const int x = qMax(0, (pix.width() - view.width()) / 2);
        const int y = qMax(0, (pix.height() - view.height()) / 2);
        const int w = qMin(view.width(), pix.width());
        const int h = qMin(view.height(), pix.height());
        pix = pix.copy(x, y, w, h);
    } else if (m_zoomPercent < 100) {
        // 缩小：画面小于窗口，居中显示，四周留黑边
        const QSize target(view.width() * m_zoomPercent / 100,
                           view.height() * m_zoomPercent / 100);
        pix = pix.scaled(target, Qt::KeepAspectRatio, Qt::FastTransformation);
    } else {
        // 100%：按窗口适配，保持纵横比
        pix = pix.scaled(view, Qt::KeepAspectRatio, Qt::FastTransformation);
    }

    m_placeholderLabel->setPixmap(pix);
    m_placeholderLabel->setAlignment(Qt::AlignCenter);
}

void VideoPanel::setStatusText(const QString &text)
{
    m_titleLabel->setText(QStringLiteral("通道%1 - %2").arg(m_channel).arg(text));
}

void VideoPanel::setZoomPercent(int percent)
{
    m_zoomPercent = qBound(10, percent, 400); // 限制 10% ~ 400%
    updateZoomLabel();
    applyNativeZoom();          // 新版：立刻改 HWND 大小
    refreshFrameDisplay();      // 旧版：立刻用当前帧重绘
    emit zoomChanged(m_zoomPercent);
}

void VideoPanel::zoomIn()
{
    setZoomPercent(m_zoomPercent + 10);
}

void VideoPanel::zoomOut()
{
    setZoomPercent(m_zoomPercent - 10);
}

void VideoPanel::resetZoom()
{
    setZoomPercent(100);
}

QSize VideoPanel::displaySize() const
{
    // 视频显示区域：实际大小 × 缩放百分比
    // 若缩放 100%，直接返回当前 m_videoWidget 尺寸
    const QSize base = m_videoWidget->size();
    if (m_zoomPercent == 100) {
        return base;
    }
    const qreal scale = static_cast<qreal>(m_zoomPercent) / 100.0;
    return base * scale;
}

void VideoPanel::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_placeholderLabel) {
        m_placeholderLabel->setGeometry(m_videoWidget->contentsRect());
    }
    applyNativeZoom();
    refreshFrameDisplay();
    emit zoomChanged(m_zoomPercent);
}

void VideoPanel::applyNativeZoom()
{
    if (!m_sdkSurface || !m_videoWidget) {
        return;
    }

    const QRect area = m_videoWidget->contentsRect();
    if (area.width() <= 0 || area.height() <= 0) {
        return;
    }

    if (m_zoomPercent == 100) {
        m_sdkSurface->setGeometry(area);
        return;
    }

    // 放大：HWND 比窗口大，父窗口裁切后只看到中心（数字变焦）
    // 缩小：HWND 比窗口小，居中，四周留黑边
    const int w = qMax(1, area.width() * m_zoomPercent / 100);
    const int h = qMax(1, area.height() * m_zoomPercent / 100);
    const int x = area.x() + (area.width() - w) / 2;
    const int y = area.y() + (area.height() - h) / 2;
    m_sdkSurface->setGeometry(x, y, w, h);
}

void VideoPanel::updateZoomLabel()
{
    m_zoomLabel->setText(QStringLiteral("缩放: %1%").arg(m_zoomPercent));
}