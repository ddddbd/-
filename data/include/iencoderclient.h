#ifndef IENCODERCLIENT_H
#define IENCODERCLIENT_H

#include <functional>
#include <string>

/*
 * IEncoderClient —— 前后端解耦的抽象接口
 *
 * 前端 MainWindow 只依赖本接口，不直接依赖具体实现类。
 * 下拉框切换时：
 *   选项1 → HikEncoderClient     （新版：SDK 画窗）
 *   选项2 → HikEncoderClientOld  （旧版：回调取流 + 自解码）
 *
 * 约定：
 *   - xxxAsync 在后端工作线程执行，完成后通过 ResultCallback 通知
 *   - 回调可能不在 UI 线程，前端需用 QueuedConnection 切回主线程
 */
class IEncoderClient
{
public:
    // 登录参数（从前端配置栏收集）
    struct LoginParam {
        std::string ip;
        int port = 8000;
        std::string username;
        std::string password;
        int channel1 = 1; // 设备通道号，不是逻辑索引
        int channel2 = 2;
    };

    // 预览窗口配置：每个通道独立
    //   hwndChannelX：新版需要，传给海康 SDK 绘制窗口
    //   width/height：旧版解码后 OpenCV 缩放目标尺寸（新版可忽略）
    struct PreviewChannel {
        void *hwnd = nullptr;
        int width = 960;
        int height = 540;
    };
    struct PreviewWindows {
        PreviewChannel channel1;
        PreviewChannel channel2;
    };

    // success=true 表示操作成功；message 为状态或错误说明（UTF-8）
    using ResultCallback = std::function<void(bool success, const std::string &message)>;

    virtual ~IEncoderClient() = default;

    virtual bool isSdkReady() const = 0;
    virtual bool isConnected() const = 0;
    virtual bool isPreviewing() const = 0;
    virtual bool isBusy() const = 0;          // 正在执行异步任务时为 true
    virtual long userId() const = 0;          // 海康登录句柄，未登录为 -1
    virtual std::string lastError() const = 0;
    virtual std::string lastStatus() const = 0;
    virtual LoginParam loginParam() const = 0;

    virtual void loginAsync(const LoginParam &param, ResultCallback callback = {}) = 0;
    virtual void logoutAsync(ResultCallback callback = {}) = 0;
    virtual void startPreviewAsync(const PreviewWindows &windows, ResultCallback callback = {}) = 0;
    virtual void stopPreviewAsync(ResultCallback callback = {}) = 0;

    // 仅旧版结构需要：动态修改解码后缩放目标尺寸（新版默认空实现）
    virtual void setOutputSize(int width, int height) { (void)width; (void)height; }

    // JPEG 截图结果（仿 XuShiHiKEncoder::captureJPEG：后端直接写文件）
    struct JpegCaptureResult {
        bool success = false;
        std::string message;    // UTF-8 状态或错误说明（含 SDK 错误码）
        std::string filename;   // 保存路径（成功时有效）
        int channelIndex = 0;   // 0=通道1, 1=通道2
    };
    using JpegCallback = std::function<void(const JpegCaptureResult &result)>;

    // 对指定逻辑通道（0/1）抓取 JPEG 并写入 filename，在后端工作线程执行
    virtual void captureJpegAsync(int channelIndex,
                                  const std::string &filename,
                                  JpegCallback callback) = 0;
};

#endif // IENCODERCLIENT_H
