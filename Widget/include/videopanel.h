#ifndef VIDEOPANEL_H
#define VIDEOPANEL_H

#include <QImage>
#include <QWidget>

class QLabel;
class QPushButton;

class VideoPanel : public QWidget
{
    Q_OBJECT

public:
    explicit VideoPanel(int channel,
                        const QColor &accentColor,
                        QWidget *parent = nullptr);

    void setStatusText(const QString &text);
    void setZoomPercent(int percent);
    int zoomPercent() const { return m_zoomPercent; }

    QWidget *videoSurface() const;

    // 返回视频显示区域当前建议的分辨率（考虑缩放后）
    // 旧版解码后 OpenCV 按此尺寸缩放
    QSize displaySize() const;

    // 预览前准备原生窗口句柄；预览后恢复占位文字
    void prepareNativeSurface();
    void setPreviewActive(bool active);

    // 设置当前视频显示模式：
    //   true  = 新版结构：SDK 直接往 HWND 画图，预览时隐藏占位标签
    //   false = 旧版结构：由前端取帧并显示到 QLabel 上，占位标签始终可见
    void setUseNativeRendering(bool native);

    // 旧版结构：把一帧 RGB 图像显示到视频区域
    void setFrame(const QImage &image);

    // 清空当前帧，恢复占位文字
    void clearFrame();

signals:
    void zoomChanged(int percent);

public slots:
    void zoomIn();
    void zoomOut();
    void resetZoom();

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void updateZoomLabel();
    void refreshFrameDisplay();
    void applyNativeZoom(); // 新版：放大/缩小 SDK 绘制用的 HWND，由父窗口裁切

    int m_channel;
    int m_zoomPercent;
    QColor m_accentColor;
    bool m_useNativeRendering = true; // 默认按新版结构：SDK 自己画窗口

    QLabel *m_titleLabel;
    QLabel *m_zoomLabel;
    QWidget *m_videoWidget;     // 裁切容器（黑底）
    QWidget *m_sdkSurface;      // 新版：海康 SDK 画到这个原生窗口
    QLabel *m_placeholderLabel;
    QPushButton *m_btnZoomIn;
    QPushButton *m_btnZoomOut;
    QPushButton *m_btnZoomReset;

    QImage m_currentFrame; // 保存最新一帧，用于窗口缩放时重新拉伸
};

#endif // VIDEOPANEL_H
