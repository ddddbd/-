#include "hikencoderclient.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4828)
#endif
#include "HCNetSDK.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace {

void copyField(char *dst, size_t dstSize, const std::string &src)
{
    if (dstSize == 0) {
        return;
    }
    const size_t n = (std::min)(src.size(), dstSize - 1);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

std::string trimCopy(const std::string &s)
{
    const auto begin = s.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) {
        return {};
    }
    const auto end = s.find_last_not_of(" \t\r\n");
    return s.substr(begin, end - begin + 1);
}

} // namespace

HikEncoderClient::HikEncoderClient()
{
    m_worker = std::thread(&HikEncoderClient::workerLoop, this);
}

HikEncoderClient::~HikEncoderClient()
{
    postTask([this]() {
        stopPreviewOnWorker();
        logoutOnWorker();
        cleanupSdkOnWorker();
    });

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stop = true;
    }
    m_cv.notify_all();

    if (m_worker.joinable()) {
        m_worker.join();
    }
}

void HikEncoderClient::workerLoop()
{
    while (true) {
        std::function<void()> task;
        {
            //为什么用 unique_lock 而不是 lock_guard
            //condition_variable::wait 需要在等待时临时释放锁，醒来再加锁。只有 unique_lock 支持这种“可解锁再锁上”，lock_guard 不行。
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this]() {
                return m_stop || !m_tasks.empty();
            });

            if (m_stop && m_tasks.empty()) {
                break;
            }

            task = std::move(m_tasks.front());
            m_tasks.pop();
        }

        if (task) {
            task();
        }
    }
}

void HikEncoderClient::postTask(std::function<void()> task)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stop) {
            return;
        }
        m_tasks.push(std::move(task));
    }
    m_cv.notify_one();
}

bool HikEncoderClient::isSdkReady() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_sdkReady;
}

bool HikEncoderClient::isConnected() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_userId >= 0;
}

bool HikEncoderClient::isPreviewing() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_realHandle1 >= 0 || m_realHandle2 >= 0;
}

bool HikEncoderClient::isBusy() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_busy;
}

long HikEncoderClient::userId() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_userId;
}

std::string HikEncoderClient::lastError() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastError;
}

std::string HikEncoderClient::lastStatus() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastStatus;
}

HikEncoderClient::LoginParam HikEncoderClient::loginParam() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_loginParam;
}

void HikEncoderClient::setBusy(bool busy)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_busy = busy;
}

void HikEncoderClient::loginAsync(const LoginParam &param, ResultCallback callback)
{
    postTask([this, param, callback]() {
        setBusy(true);
        const bool ok = loginOnWorker(param);
        const std::string message = ok ? lastStatus() : lastError();
        setBusy(false);
        if (callback) {
            callback(ok, message);
        }
    });
}

void HikEncoderClient::logoutAsync(ResultCallback callback)
{
    postTask([this, callback]() {
        setBusy(true);
        stopPreviewOnWorker();
        logoutOnWorker();
        const std::string message = lastStatus();
        const bool ok = !isConnected();
        setBusy(false);
        if (callback) {
            callback(ok, message);
        }
    });
}

void HikEncoderClient::startPreviewAsync(const PreviewWindows &windows, ResultCallback callback)
{
    postTask([this, windows, callback]() {
        setBusy(true);
        const bool ok = startPreviewOnWorker(windows);
        const std::string message = ok ? lastStatus() : lastError();
        setBusy(false);
        if (callback) {
            callback(ok, message);
        }
    });
}

void HikEncoderClient::stopPreviewAsync(ResultCallback callback)
{
    postTask([this, callback]() {
        setBusy(true);
        stopPreviewOnWorker();
        const std::string message = lastStatus();
        setBusy(false);
        if (callback) {
            callback(true, message);
        }
    });
}

void HikEncoderClient::captureJpegAsync(int channelIndex,
                                        const std::string &filename,
                                        JpegCallback callback)
{
    postTask([this, channelIndex, filename, callback]() {
        const JpegCaptureResult result = doCaptureJpegOnWorker(channelIndex, filename);
        if (callback) {
            callback(result);
        }
    });
}

IEncoderClient::JpegCaptureResult HikEncoderClient::doCaptureJpegOnWorker(
    int channelIndex, const std::string &filename)
{
    // 仿 XuShiHiKEncoder::captureJPEG：
    //   NET_DVR_CaptureJPEGPicture_NEW + 直接写文件
    JpegCaptureResult result;
    result.channelIndex = channelIndex;
    result.filename = filename;

    long userId = -1;
    int devChannel = 1;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        userId = m_userId;
        devChannel = (channelIndex == 0) ? m_loginParam.channel1
                                           : m_loginParam.channel2;
    }

    if (userId < 0) {
        result.message = u8"设备未登录，无法截图";
        return result;
    }
    if (devChannel <= 0) {
        result.message = u8"截图通道号无效";
        return result;
    }
    if (filename.empty()) {
        result.message = u8"截图文件名无效";
        return result;
    }

    NET_DVR_JPEGPARA jpegPara;
    std::memset(&jpegPara, 0, sizeof(jpegPara));
    jpegPara.wPicQuality = 0; // 最好质量
    jpegPara.wPicSize = 2;    // D1（现场编码器不支持 0xff 自动分辨率）

    const int kMaxBufferSize = 5 * 1024 * 1024;
    std::vector<char> jpegBuffer(static_cast<std::size_t>(kMaxBufferSize));
    DWORD sizeReturned = 0;

    const BOOL ok = NET_DVR_CaptureJPEGPicture_NEW(
        static_cast<LONG>(userId),
        static_cast<LONG>(devChannel),
        &jpegPara,
        jpegBuffer.data(),
        static_cast<DWORD>(kMaxBufferSize),
        &sizeReturned);

    if (!ok) {
        result.message = formatSdkError(u8"通道截图失败");
        return result;
    }
    if (sizeReturned == 0) {
        result.message = formatSdkError(u8"截图返回大小为0");
        return result;
    }

    FILE *file = nullptr;
    if (fopen_s(&file, filename.c_str(), "wb") != 0 || file == nullptr) {
        result.message = u8"无法打开截图文件";
        return result;
    }
    const std::size_t written = std::fwrite(
        jpegBuffer.data(), 1, static_cast<std::size_t>(sizeReturned), file);
    std::fclose(file);

    if (written != static_cast<std::size_t>(sizeReturned)) {
        result.message = u8"图片保存失败，写入字节数不匹配";
        return result;
    }

    char msg[256];
    std::snprintf(msg, sizeof(msg), u8"通道%d截图成功，%u 字节",
                  devChannel, static_cast<unsigned>(sizeReturned));
    result.message = msg;
    result.success = true;
    return result;
}

bool HikEncoderClient::initializeSdkOnWorker()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_sdkReady) {
            return true;
        }
    }

    if (!NET_DVR_Init()) {
        setError(formatSdkError(u8"NET_DVR_Init 失败"));
        return false;
    }

    NET_DVR_SetConnectTime(5000, 3);
    NET_DVR_SetReconnect(10000, TRUE);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_sdkReady = true;
    }
    setStatus(u8"海康 SDK 初始化成功");
    return true;
}

void HikEncoderClient::cleanupSdkOnWorker()
{
    bool ready = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        ready = m_sdkReady;
    }
    if (!ready) {
        return;
    }

    NET_DVR_Cleanup();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_sdkReady = false;
    }
}

bool HikEncoderClient::loginOnWorker(const LoginParam &param)
{
    const std::string ip = trimCopy(param.ip);
    const std::string username = trimCopy(param.username);

    if (ip.empty()) {
        setError(u8"IP 地址不能为空");
        return false;
    }
    if (param.port <= 0 || param.port > 65535) {
        setError(u8"端口无效");
        return false;
    }
    if (username.empty()) {
        setError(u8"用户名不能为空");
        return false;
    }

    if (!initializeSdkOnWorker()) {
        return false;
    }

    const bool needLogout = [this]() {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_userId >= 0;
    }();
    if (needLogout) {
        stopPreviewOnWorker();
        logoutOnWorker();
    }

    char ipBuf[64] = {};
    char userBuf[64] = {};
    char passBuf[64] = {};
    copyField(ipBuf, sizeof(ipBuf), ip);
    copyField(userBuf, sizeof(userBuf), username);
    copyField(passBuf, sizeof(passBuf), param.password);

    NET_DVR_DEVICEINFO_V30 deviceInfo;
    std::memset(&deviceInfo, 0, sizeof(deviceInfo));

    const LONG userId = NET_DVR_Login_V30(
        ipBuf,
        static_cast<WORD>(param.port),
        userBuf,
        passBuf,
        &deviceInfo);
    if (userId < 0) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), u8"登录失败 %s:%d", ip.c_str(), param.port);
        setError(formatSdkError(buf));
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_userId = userId;
        m_loginParam = param;
        m_loginParam.ip = ip;
        m_loginParam.username = username;
        m_lastError.clear();
    }

    const int channels = deviceInfo.byChanNum + deviceInfo.byIPChanNum;
    char okMsg[192];
    std::snprintf(okMsg, sizeof(okMsg),
                  u8"登录成功 %s:%d 用户ID=%ld 通道数≈%d",
                  ip.c_str(), param.port, static_cast<long>(userId), channels);
    setStatus(okMsg);
    return true;
}

void HikEncoderClient::logoutOnWorker()
{
    long userId = -1;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        userId = m_userId;
    }
    if (userId < 0) {
        return;
    }

    if (!NET_DVR_Logout(userId)) {
        setError(formatSdkError(u8"注销失败"));
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_userId = -1;
    }
    setStatus(u8"已断开连接");
}

long HikEncoderClient::startOnePreview(long userId, int channel, void *hwnd)
{
    if (hwnd == nullptr) {
        return -1;
    }

    NET_DVR_PREVIEWINFO previewInfo;
    std::memset(&previewInfo, 0, sizeof(previewInfo));
    previewInfo.lChannel = channel;
    previewInfo.dwStreamType = 0;   // 主码流
    previewInfo.dwLinkMode = 0;     // TCP
    previewInfo.hPlayWnd = static_cast<HWND>(hwnd);
    previewInfo.bBlocked = 1;       // 阻塞取流，启动更稳
    previewInfo.dwDisplayBufNum = 1;

    return NET_DVR_RealPlay_V40(userId, &previewInfo, nullptr, nullptr);
}

bool HikEncoderClient::startPreviewOnWorker(const PreviewWindows &windows)
{
    long userId = -1;
    int channel1 = 1;
    int channel2 = 2;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        userId = m_userId;
        channel1 = m_loginParam.channel1;
        channel2 = m_loginParam.channel2;
    }

    if (userId < 0) {
        setError(u8"设备未登录，无法预览");
        return false;
    }
    if (windows.channel1.hwnd == nullptr || windows.channel2.hwnd == nullptr) {
        setError(u8"预览窗口句柄无效");
        return false;
    }

    // 若已在预览，先停掉再开
    stopPreviewOnWorker();

    const LONG handle1 = startOnePreview(userId, channel1, windows.channel1.hwnd);
    if (handle1 < 0) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), u8"通道%d预览失败", channel1);
        setError(formatSdkError(buf));
        return false;
    }

    const LONG handle2 = startOnePreview(userId, channel2, windows.channel2.hwnd);
    if (handle2 < 0) {
        NET_DVR_StopRealPlay(handle1);
        char buf[128];
        std::snprintf(buf, sizeof(buf), u8"通道%d预览失败", channel2);
        setError(formatSdkError(buf));
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_realHandle1 = handle1;
        m_realHandle2 = handle2;
        m_lastError.clear();
    }

    char okMsg[160];
    std::snprintf(okMsg, sizeof(okMsg),
                  u8"预览已启动  通道%d / 通道%d", channel1, channel2);
    setStatus(okMsg);
    return true;
}

void HikEncoderClient::stopPreviewOnWorker()
{
    long handle1 = -1;
    long handle2 = -1;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        handle1 = m_realHandle1;
        handle2 = m_realHandle2;
        m_realHandle1 = -1;
        m_realHandle2 = -1;
    }

    if (handle1 >= 0) {
        NET_DVR_StopRealPlay(handle1);
    }
    if (handle2 >= 0) {
        NET_DVR_StopRealPlay(handle2);
    }

    if (handle1 >= 0 || handle2 >= 0) {
        setStatus(u8"预览已停止");
    }
}

void HikEncoderClient::setError(const std::string &error)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lastError = error;
    m_lastStatus = error;
}

void HikEncoderClient::setStatus(const std::string &status)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lastStatus = status;
}

std::string HikEncoderClient::formatSdkError(const std::string &prefix) const
{
    const DWORD err = NET_DVR_GetLastError();
    char buf[256];
    std::snprintf(buf, sizeof(buf), u8"%s (错误码=%u)", prefix.c_str(),
                  static_cast<unsigned>(err));
    return buf;
}