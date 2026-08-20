#ifndef HIKENCODERCLIENT_H
#define HIKENCODERCLIENT_H

#include "iencoderclient.h"

#include <functional>
#include <condition_variable>
#include <mutex>
#include <queue>
#include <thread>

// Option1: new-structure backend (RealPlay_V40)
class HikEncoderClient : public IEncoderClient
{
public:
    HikEncoderClient();
    ~HikEncoderClient() override;

    HikEncoderClient(const HikEncoderClient &) = delete;
    HikEncoderClient &operator=(const HikEncoderClient &) = delete;

    bool isSdkReady() const override;
    bool isConnected() const override;
    bool isPreviewing() const override;
    bool isBusy() const override;
    long userId() const override;
    std::string lastError() const override;
    std::string lastStatus() const override;
    LoginParam loginParam() const override;

    void loginAsync(const LoginParam &param, ResultCallback callback = {}) override;
    void logoutAsync(ResultCallback callback = {}) override;
    void startPreviewAsync(const PreviewWindows &windows, ResultCallback callback = {}) override;
    void stopPreviewAsync(ResultCallback callback = {}) override;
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
    bool startPreviewOnWorker(const PreviewWindows &windows);
    void stopPreviewOnWorker();
    long startOnePreview(long userId, int channel, void *hwnd);

    // 仿 XuShiHiKEncoder::captureJPEG：NET_DVR_CaptureJPEGPicture_NEW + 写文件
    JpegCaptureResult doCaptureJpegOnWorker(int channelIndex, const std::string &filename);

    void setError(const std::string &error);
    void setStatus(const std::string &status);
    std::string formatSdkError(const std::string &prefix) const;
    void setBusy(bool busy);

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::queue<std::function<void()>> m_tasks;
    std::thread m_worker;
    bool m_stop = false;

    bool m_sdkReady = false;
    long m_userId = -1;
    long m_realHandle1 = -1;
    long m_realHandle2 = -1;
    bool m_busy = false;
    LoginParam m_loginParam;
    std::string m_lastError;
    std::string m_lastStatus;
};

#endif // HIKENCODERCLIENT_H