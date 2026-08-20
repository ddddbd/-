#include "hikencoderclientold.h"
#include "streamdecodechannel.h"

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

/*
 * HikEncoderClientOld 实现要点：
 *   - 登录/登出/启停预览：丢进 m_worker 任务队列，避免卡住 UI 主线程
 *   - 取流：RealPlay_V30 + hPlayWnd=nullptr + 数据回调
 *   - 解码：每通道一个 StreamDecodeChannel（PlayM4 + OpenCV）
 */

namespace {

// 拷贝到海康 SDK 需要的可写 char 缓冲（不能直接传 std::string::c_str() 的 const）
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

HikEncoderClientOld::HikEncoderClientOld()
{
    // 构造即启动工作线程，之后所有登录/预览控制都 postTask 进来
    m_worker = std::thread(&HikEncoderClientOld::workerLoop, this);
}

HikEncoderClientOld::~HikEncoderClientOld()
{
    // 先在工作线程上有序停预览、登出、清理 SDK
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

// 工作线程：阻塞等待任务 → 取出执行 → 循环
void HikEncoderClientOld::workerLoop()
{
    while (true) {
        std::function<void()> task;
        {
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
            task(); // 在锁外执行，避免长时间占着 m_mutex
        }
    }
}

void HikEncoderClientOld::postTask(std::function<void()> task)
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

bool HikEncoderClientOld::isSdkReady() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_sdkReady;
}

bool HikEncoderClientOld::isConnected() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_userId >= 0;
}

bool HikEncoderClientOld::isPreviewing() const
{
    return m_realHandle1.load() >= 0 || m_realHandle2.load() >= 0;
}

bool HikEncoderClientOld::isBusy() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_busy;
}

long HikEncoderClientOld::userId() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_userId;
}

std::string HikEncoderClientOld::lastError() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastError;
}

std::string HikEncoderClientOld::lastStatus() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastStatus;
}

HikEncoderClientOld::LoginParam HikEncoderClientOld::loginParam() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_loginParam;
}

void HikEncoderClientOld::setBusy(bool busy)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_busy = busy;
}

void HikEncoderClientOld::loginAsync(const LoginParam &param, ResultCallback callback)
{
    // 投递到工作线程执行，避免 NET_DVR_Login_V30 阻塞 UI
    postTask([this, param, callback]() {
        setBusy(true);
        const bool ok = loginOnWorker(param);
        const std::string message = ok ? lastStatus() : lastError();
        setBusy(false);
        if (callback) {
            callback(ok, message); // 注意：回调仍在工作线程，UI 侧需 QueuedConnection
        }
    });
}

void HikEncoderClientOld::logoutAsync(ResultCallback callback)
{
    postTask([this, callback]() {
        setBusy(true);
        stopPreviewOnWorker(); // 登出前必须先停预览
        logoutOnWorker();
        const std::string message = lastStatus();
        const bool ok = !isConnected();
        setBusy(false);
        if (callback) {
            callback(ok, message);
        }
    });
}

void HikEncoderClientOld::startPreviewAsync(const PreviewWindows &windows, ResultCallback callback)
{
    // 旧版不使用 HWND，两路使用各自独立的 width/height 作为 OpenCV 缩放目标尺寸
    postTask([this, windows, callback]() {
        setBusy(true);
        const bool ok = startPreviewOnWorker(windows.channel1.width, windows.channel1.height,
                                             windows.channel2.width, windows.channel2.height);
        const std::string message = ok ? lastStatus() : lastError();
        setBusy(false);
        if (callback) {
            callback(ok, message);
        }
    });
}

void HikEncoderClientOld::stopPreviewAsync(ResultCallback callback)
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

void HikEncoderClientOld::captureJpegAsync(int channelIndex,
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

IEncoderClient::JpegCaptureResult HikEncoderClientOld::doCaptureJpegOnWorker(
    int channelIndex, const std::string &filename)
{
    // 仿 XuShiHiKEncoder::captureJPEG（旧版后端独立实现，参数与新版相同）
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

void HikEncoderClientOld::setOutputSize(int width, int height)
{
    // 动态修改两路解码管道的输出尺寸，processRawFrame 中立即生效
    // 这里作为统一接口，两路使用相同尺寸；前端也可改为分别调用
    if (m_decodeCh1) {
        m_decodeCh1->setOutputSize(width, height);
    }
    if (m_decodeCh2) {
        m_decodeCh2->setOutputSize(width, height);
    }
}

void HikEncoderClientOld::setOutputSize(int channelIndex, int width, int height)
{
    if (channelIndex == 0 && m_decodeCh1) {
        m_decodeCh1->setOutputSize(width, height);
    } else if (channelIndex == 1 && m_decodeCh2) {
        m_decodeCh2->setOutputSize(width, height);
    }
}

bool HikEncoderClientOld::initializeSdkOnWorker()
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

void HikEncoderClientOld::cleanupSdkOnWorker()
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

bool HikEncoderClientOld::loginOnWorker(const LoginParam &param)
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

void HikEncoderClientOld::logoutOnWorker()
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



std::uint64_t HikEncoderClientOld::streamPacketCount() const
{
    return m_streamPackets.load();
}

std::uint64_t HikEncoderClientOld::streamByteCount() const
{
    return m_streamBytes.load();
}

std::uint64_t HikEncoderClientOld::sysHeadCount() const
{
    return m_sysHeads.load();
}

void HikEncoderClientOld::resetStreamStats()
{
    m_streamPackets.store(0);
    m_streamBytes.store(0);
    m_sysHeads.store(0);
}

/*
 * 海康 RealPlay 数据回调（C 风格，SDK 线程调用）。
 * pUser 在 startOneStream 里传入 this。
 * ★ 这里不能做解码/OpenCV/UI，只能尽快转给 onRealData。
 */
void CALLBACK hikOldRealDataCallback(LONG lRealHandle,
                                    DWORD dwDataType,
                                    BYTE *pBuffer,
                                    DWORD dwBufSize,
                                    void *pUser)
{
    auto *self = static_cast<HikEncoderClientOld *>(pUser);
    if (self == nullptr) {
        return;
    }
    self->onRealData(lRealHandle, dwDataType, pBuffer, dwBufSize);
}

/*
 * 取流回调核心：
 *   1) 更新统计
 *   2) 用 realHandle 找到通道
 *   3) 拷贝入 StreamDecodeChannel 码流队列后立刻返回
 */
void HikEncoderClientOld::onRealData(long realHandle,
                                    unsigned long dataType,
                                    unsigned char *buffer,
                                    unsigned long bufSize)
{
    if (dataType == NET_DVR_SYSHEAD) {
        // 系统头：PlayM4_OpenStream 需要；两路各会来一次
        m_sysHeads.fetch_add(1, std::memory_order_relaxed);
    } else if (dataType == NET_DVR_STREAMDATA) {
        // 编码后的视频码流包
        m_streamPackets.fetch_add(1, std::memory_order_relaxed);
        m_streamBytes.fetch_add(bufSize, std::memory_order_relaxed);
    } else {
        return;
    }

    StreamDecodeChannel *channel = channelByRealHandle(realHandle);
    if (channel == nullptr) {
        return; // 可能正在 stop，句柄已清空
    }
    channel->enqueueFromSdk(dataType, buffer, bufSize);
}

// 两路共用同一个回调函数，靠 RealPlay 句柄区分通道。
// 阻塞取流返回前句柄还没 store，此时靠 m_startingChannel 接住 SYSHEAD。
StreamDecodeChannel *HikEncoderClientOld::channelByRealHandle(long realHandle)
{
    if (realHandle >= 0) {
        if (realHandle == m_realHandle1.load(std::memory_order_acquire) && m_decodeCh1) {
            return m_decodeCh1.get();
        }
        if (realHandle == m_realHandle2.load(std::memory_order_acquire) && m_decodeCh2) {
            return m_decodeCh2.get();
        }
    }

    const int starting = m_startingChannel.load(std::memory_order_acquire);
    if (starting == 0 && m_decodeCh1) {
        return m_decodeCh1.get();
    }
    if (starting == 1 && m_decodeCh2) {
        return m_decodeCh2.get();
    }
    return nullptr;
}

std::uint64_t HikEncoderClientOld::decodedFrameCount(int channelIndex) const
{
    if (channelIndex == 0 && m_decodeCh1) {
        return m_decodeCh1->decodedFrameCount();
    }
    if (channelIndex == 1 && m_decodeCh2) {
        return m_decodeCh2->decodedFrameCount();
    }
    return 0;
}

std::uint64_t HikEncoderClientOld::droppedPacketCount(int channelIndex) const
{
    if (channelIndex == 0 && m_decodeCh1) {
        return m_decodeCh1->droppedPacketCount();
    }
    if (channelIndex == 1 && m_decodeCh2) {
        return m_decodeCh2->droppedPacketCount();
    }
    return 0;
}

bool HikEncoderClientOld::takeLatestFrame(int channelIndex, StreamDecodeChannel::DecodedFrame &out)
{
    if (channelIndex == 0 && m_decodeCh1) {
        return m_decodeCh1->takeLatestFrame(out);
    }
    if (channelIndex == 1 && m_decodeCh2) {
        return m_decodeCh2->takeLatestFrame(out);
    }
    return false;
}

/*
 * 启动单路取流：
 *   hPlayWnd = nullptr  → SDK 不画窗口
 *   回调 hikOldRealDataCallback → 我们自己收编码码流
 *   bBlocked = TRUE     → 阻塞取流，启动更稳
 */
bool HikEncoderClientOld::startPreviewOnWorker()
{
    // 未指定尺寸时走旧默认（兜底，通常由 startPreviewAsync 显式传入）
    return startPreviewOnWorker(960, 540, 960, 540);
}

long HikEncoderClientOld::startOneStream(long userId, int channel)
{
    NET_DVR_CLIENTINFO clientInfo;
    std::memset(&clientInfo, 0, sizeof(clientInfo));
    clientInfo.lChannel = channel;       // 设备通道号（登录参数里的 channel1/2）
    clientInfo.lLinkMode = 0;            // 0 = TCP + 主码流
    clientInfo.hPlayWnd = nullptr;       // ★ 旧版关键：不要 SDK 画图
    clientInfo.sMultiCastIP = nullptr;
    return NET_DVR_RealPlay_V30(
        static_cast<LONG>(userId),
        &clientInfo,
        hikOldRealDataCallback,
        this,   // pUser，回调里转回 HikEncoderClientOld*
        TRUE);
}

bool HikEncoderClientOld::startPreviewOnWorker(int targetWidth1, int targetHeight1,
                                              int targetWidth2, int targetHeight2)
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
        setError(u8"设备未登录，无法取流");
        return false;
    }

    // 若已在预览，先完整停干净再开
    stopPreviewOnWorker();
    resetStreamStats();

    // 先建解码管道并启动解码线程，再 RealPlay，避免码流先到却无人收
    m_decodeCh1 = std::make_unique<StreamDecodeChannel>(0);
    m_decodeCh2 = std::make_unique<StreamDecodeChannel>(1);
    m_decodeCh1->setOutputSize(targetWidth1, targetHeight1);
    m_decodeCh2->setOutputSize(targetWidth2, targetHeight2);
    m_decodeCh1->start();
    m_decodeCh2->start();

    // bBlocked=TRUE 时，RealPlay 返回前就会回调 SYSHEAD，必须先标记正在启动的通道
    m_startingChannel.store(0, std::memory_order_release);
    const LONG handle1 = static_cast<LONG>(startOneStream(userId, channel1));
    if (handle1 < 0) {
        m_startingChannel.store(-1, std::memory_order_release);
        stopPreviewOnWorker();
        char buf[128];
        std::snprintf(buf, sizeof(buf), u8"通道%d取流失败", channel1);
        setError(formatSdkError(buf));
        return false;
    }
    m_realHandle1.store(handle1, std::memory_order_release);

    m_startingChannel.store(1, std::memory_order_release);
    const LONG handle2 = static_cast<LONG>(startOneStream(userId, channel2));
    if (handle2 < 0) {
        m_startingChannel.store(-1, std::memory_order_release);
        stopPreviewOnWorker();
        char buf[128];
        std::snprintf(buf, sizeof(buf), u8"通道%d取流失败", channel2);
        setError(formatSdkError(buf));
        return false;
    }
    m_realHandle2.store(handle2, std::memory_order_release);
    m_startingChannel.store(-1, std::memory_order_release);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_lastError.clear();
    }

    char okMsg[192];
    std::snprintf(okMsg, sizeof(okMsg),
                  u8"取流+解码已启动  通道%d / 通道%d",
                  channel1, channel2);
    setStatus(okMsg);
    return true;
}

void HikEncoderClientOld::stopPreviewOnWorker()
{
    m_startingChannel.store(-1, std::memory_order_release);

    // 先把句柄置 -1，减少 stop 过程中回调再入队
    const long handle1 = m_realHandle1.exchange(-1, std::memory_order_acq_rel);
    const long handle2 = m_realHandle2.exchange(-1, std::memory_order_acq_rel);

    if (handle1 >= 0) {
        NET_DVR_StopRealPlay(static_cast<LONG>(handle1));
    }
    if (handle2 >= 0) {
        NET_DVR_StopRealPlay(static_cast<LONG>(handle2));
    }

    // 再停解码线程 / 释放 PlayM4
    if (m_decodeCh1) {
        m_decodeCh1->stop();
        m_decodeCh1.reset();
    }
    if (m_decodeCh2) {
        m_decodeCh2->stop();
        m_decodeCh2.reset();
    }

    if (handle1 >= 0 || handle2 >= 0) {
        setStatus(u8"取流已停止");
    }
}

void HikEncoderClientOld::setError(const std::string &error)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lastError = error;
    m_lastStatus = error;
}

void HikEncoderClientOld::setStatus(const std::string &status)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lastStatus = status;
}

std::string HikEncoderClientOld::formatSdkError(const std::string &prefix) const
{
    const DWORD err = NET_DVR_GetLastError();
    char buf[256];
    std::snprintf(buf, sizeof(buf), u8"%s (错误码=%u)", prefix.c_str(),
                  static_cast<unsigned>(err));
    return buf;
}