#ifndef HIKENCODERCLIENTOLD_H
#define HIKENCODERCLIENTOLD_H

#include "iencoderclient.h"
#include "streamdecodechannel.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>

/*
 * ============================================================================
 * HikEncoderClientOld —— 选项2「旧版结构」后端
 * ============================================================================
 *
 * 与新版 HikEncoderClient 的核心区别：
 *   新版：把 HWND 传给 RealPlay_V40，由海康 SDK 自己解码并画到窗口。
 *   旧版：hPlayWnd = nullptr，用 RealPlay_V30 回调拿编码码流，自己解码处理。
 *
 * 线程模型：
 *   1) m_worker          ：登录/登出/启停预览等控制任务（与新版相同的任务队列模式）
 *   2) 海康 SDK 取流回调 ：hikOldRealDataCallback → onRealData → 入 StreamDecodeChannel 码流队列
 *   3) 每通道解码线程    ：StreamDecodeChannel 内部（PlayM4 喂流 + OpenCV）
 *
 * 双通道：
 *   m_decodeCh1 / m_decodeCh2 各管一路；
 *   用 RealPlay 返回的 realHandle 区分回调属于哪一路。
 */
class HikEncoderClientOld : public IEncoderClient
{
public:
    HikEncoderClientOld();
    ~HikEncoderClientOld() override;

    HikEncoderClientOld(const HikEncoderClientOld &) = delete;
    HikEncoderClientOld &operator=(const HikEncoderClientOld &) = delete;

    bool isSdkReady() const override;
    bool isConnected() const override;
    bool isPreviewing() const override;
    bool isBusy() const override;
    long userId() const override;
    std::string lastError() const override;
    std::string lastStatus() const override;
    LoginParam loginParam() const override;

    // ---- 统计 / 取帧（供 UI 或调试）----
    std::uint64_t streamPacketCount() const;                 // 收到的码流包总数（两路合计）
    std::uint64_t streamByteCount() const;                   // 收到的码流字节总数
    std::uint64_t sysHeadCount() const;                      // 系统头次数
    std::uint64_t decodedFrameCount(int channelIndex) const; // channelIndex: 0 或 1
    std::uint64_t droppedPacketCount(int channelIndex) const;

    // 取指定通道最新 BGR 帧（OpenCV 处理后）；无则返回 false
    bool takeLatestFrame(int channelIndex, StreamDecodeChannel::DecodedFrame &out);

    // 海康 RealPlay 数据回调最终会进这里（SDK 线程）
    void onRealData(long realHandle,
                    unsigned long dataType,
                    unsigned char *buffer,
                    unsigned long bufSize);

    void loginAsync(const LoginParam &param, ResultCallback callback = {}) override;
    void logoutAsync(ResultCallback callback = {}) override;
    void startPreviewAsync(const PreviewWindows &windows, ResultCallback callback = {}) override;
    void stopPreviewAsync(ResultCallback callback = {}) override;
    void setOutputSize(int width, int height) override;
    void setOutputSize(int channelIndex, int width, int height);
    void captureJpegAsync(int channelIndex,
                          const std::string &filename,
                          JpegCallback callback) override;

private:
    void workerLoop();
    void postTask(std::function<void()> task);

    bool initializeSdkOnWorker();
    void cleanupSdkOnWorker();
    bool loginOnWorker(const LoginParam &param);
    void logoutOnWorker();
    bool startPreviewOnWorker();
    bool startPreviewOnWorker(int targetWidth1, int targetHeight1,
                               int targetWidth2, int targetHeight2);
    void stopPreviewOnWorker();

    // 启动单路 RealPlay_V30（无窗口，带数据回调）
    long startOneStream(long userId, int channel);

    // 仿 XuShiHiKEncoder::captureJPEG（旧版后端独立实现）
    JpegCaptureResult doCaptureJpegOnWorker(int channelIndex, const std::string &filename);

    void setError(const std::string &error);
    void setStatus(const std::string &status);
    std::string formatSdkError(const std::string &prefix) const;
    void setBusy(bool busy);
    void resetStreamStats();

    // 根据 RealPlay 句柄找到对应解码通道
    StreamDecodeChannel *channelByRealHandle(long realHandle);

    // ---- 控制任务队列（登录工作线程）----
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::queue<std::function<void()>> m_tasks;
    std::thread m_worker;
    bool m_stop = false;

    bool m_sdkReady = false;
    long m_userId = -1;

    // RealPlay 句柄用 atomic：取流回调线程会读，启停预览线程会写
    std::atomic<long> m_realHandle1{-1};
    std::atomic<long> m_realHandle2{-1};

    // RealPlay_V30(bBlocked=TRUE) 返回前就会回调 SYSHEAD，此时句柄还没 store。
    // 0=正在启动通道1，1=正在启动通道2，-1=没有启动中的通道。
    std::atomic<int> m_startingChannel{-1};

    bool m_busy = false;
    LoginParam m_loginParam;
    std::string m_lastError;
    std::string m_lastStatus;

    // 两路独立解码管道
    std::unique_ptr<StreamDecodeChannel> m_decodeCh1;
    std::unique_ptr<StreamDecodeChannel> m_decodeCh2;

    std::atomic<std::uint64_t> m_streamPackets{0};
    std::atomic<std::uint64_t> m_streamBytes{0};
    std::atomic<std::uint64_t> m_sysHeads{0};
};

#endif
