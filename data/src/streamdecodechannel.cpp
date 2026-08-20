#include "streamdecodechannel.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4828) // HCNetSDK/plaympeg4 头文件可能含非 UTF-8 注释
#endif
#include "HCNetSDK.h"
#include "plaympeg4.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <opencv2/imgproc.hpp>
#include <opencv2/core.hpp>

#include <unordered_map>

namespace {

/*
 * PlayM4_SetDecCallBack 的回调签名里没有 void* 用户指针（Win64 下 long 也不能安全塞 this）。
 * 因此用「PlayM4 端口号 → StreamDecodeChannel*」全局表，在回调里反查对象。
 */
std::mutex g_portMapMutex;
std::unordered_map<long, StreamDecodeChannel *> g_portMap;

void registerPort(long port, StreamDecodeChannel *self)
{
    std::lock_guard<std::mutex> lock(g_portMapMutex);
    g_portMap[port] = self;
}

void unregisterPort(long port)
{
    std::lock_guard<std::mutex> lock(g_portMapMutex);
    g_portMap.erase(port);
}

StreamDecodeChannel *findByPort(long port)
{
    std::lock_guard<std::mutex> lock(g_portMapMutex);
    const auto it = g_portMap.find(port);
    return it == g_portMap.end() ? nullptr : it->second;
}

// 把 cv::Mat 拷成连续 vector，方便跨线程传递、后续交给 Qt/QImage
void copyMatToVector(const cv::Mat &mat, std::vector<unsigned char> &out)
{
    if (mat.empty()) {
        out.clear();
        return;
    }
    if (mat.isContinuous()) {
        out.assign(mat.datastart, mat.dataend);
        return;
    }
    // 非连续时按行拷贝，避免把 step 空洞也算进去
    out.resize(static_cast<std::size_t>(mat.total() * mat.elemSize()));
    std::size_t offset = 0;
    for (int r = 0; r < mat.rows; ++r) {
        const std::size_t rowBytes = static_cast<std::size_t>(mat.cols * mat.elemSize());
        std::memcpy(out.data() + offset, mat.ptr(r), rowBytes);
        offset += rowBytes;
    }
}

} // namespace

StreamDecodeChannel::StreamDecodeChannel(int channelIndex)
    : m_channelIndex(channelIndex)
{
}

StreamDecodeChannel::~StreamDecodeChannel()
{
    stop(); // 析构必须停线程，否则解码线程还在访问 this
}

void StreamDecodeChannel::setOutputSize(int width, int height)
{
    // <=0 视为「该维无效」；两边都无效时 processRawFrame 会跳过 resize
    m_outputWidth.store(width > 0 ? width : 0, std::memory_order_release);
    m_outputHeight.store(height > 0 ? height : 0, std::memory_order_release);
}

void StreamDecodeChannel::start()
{
    stop(); // 先干净停掉旧线程/旧队列，允许重复 start

    {
        std::lock_guard<std::mutex> lock(m_workMutex);
        m_packets.clear();
        m_rawFrames.clear();
        m_running = true;
    }
    {
        std::lock_guard<std::mutex> lock(m_frameMutex);
        m_frames.clear();
    }

    m_droppedPackets.store(0);
    m_droppedRawFrames.store(0);
    m_decodedFrames.store(0);

    // 启动本通道专属解码线程（与 HikEncoderClientOld 的登录工作线程是分开的）
    m_decodeThread = std::thread(&StreamDecodeChannel::decodeLoop, this);
}

void StreamDecodeChannel::stop()
{
    {
        std::lock_guard<std::mutex> lock(m_workMutex);
        if (!m_running && !m_decodeThread.joinable()) {
            return; // 已经停过
        }
        m_running = false;
    }
    m_workCv.notify_all(); // 唤醒可能卡在 wait 上的解码线程

    if (m_decodeThread.joinable()) {
        m_decodeThread.join();
    }

    // 线程退出后再关 PlayM4，避免回调还在跑时 FreePort
    closePlayM4();

    {
        std::lock_guard<std::mutex> lock(m_workMutex);
        m_packets.clear();
        m_rawFrames.clear();
    }
    {
        std::lock_guard<std::mutex> lock(m_frameMutex);
        m_frames.clear();
    }
}

std::uint64_t StreamDecodeChannel::queuedPacketCount() const
{
    std::lock_guard<std::mutex> lock(m_workMutex);
    return static_cast<std::uint64_t>(m_packets.size());
}

// ---------------------------------------------------------------------------
// SDK 取流回调线程入口：只拷贝码流，立刻返回
// ---------------------------------------------------------------------------
void StreamDecodeChannel::enqueueFromSdk(unsigned long dataType,
                                         const unsigned char *buffer,
                                         unsigned long bufSize)
{
    if (buffer == nullptr || bufSize == 0) {
        return;
    }

    PacketType type;
    if (dataType == NET_DVR_SYSHEAD) {
        type = PacketType::SysHead;       // 系统头：后面 OpenStream 要用
    } else if (dataType == NET_DVR_STREAMDATA) {
        type = PacketType::StreamData;    // 编码码流数据
    } else {
        return; // 其它类型（如音频）当前忽略
    }

    Packet packet;
    packet.type = type;
    // 关键：必须拷贝。回调返回后 pBuffer 指向的内存可能被 SDK 复用/释放
    packet.data.assign(buffer, buffer + bufSize);

    {
        std::lock_guard<std::mutex> lock(m_workMutex);
        if (!m_running) {
            return;
        }
        // 队列满：丢最旧包，保证实时性（延迟比完整性更重要）
        while (m_packets.size() >= kMaxPacketQueue) {
            m_packets.pop_front();
            m_droppedPackets.fetch_add(1, std::memory_order_relaxed);
        }
        m_packets.push_back(std::move(packet));
    }
    m_workCv.notify_one();
}

void StreamDecodeChannel::enqueueRawFrame(RawFrame &&frame)
{
    {
        std::lock_guard<std::mutex> lock(m_workMutex);
        if (!m_running) {
            return;
        }
        while (m_rawFrames.size() >= kMaxRawFrameQueue) {
            m_rawFrames.pop_front();
            m_droppedRawFrames.fetch_add(1, std::memory_order_relaxed);
        }
        m_rawFrames.push_back(std::move(frame));
    }
    m_workCv.notify_one();
}

bool StreamDecodeChannel::takeLatestFrame(DecodedFrame &out)
{
    std::lock_guard<std::mutex> lock(m_frameMutex);
    if (m_frames.empty()) {
        return false;
    }
    // 只要最新一帧，中间积压全部丢掉（预览场景）
    out = std::move(m_frames.back());
    m_frames.clear();
    return true;
}

void StreamDecodeChannel::pushDecodedFrame(DecodedFrame &&frame)
{
    std::lock_guard<std::mutex> lock(m_frameMutex);
    while (m_frames.size() >= kMaxFrameQueue) {
        m_frames.pop_front();
    }
    m_frames.push_back(std::move(frame));
    m_decodedFrames.fetch_add(1, std::memory_order_relaxed);
}

/*
 * PlayM4 解码回调（C 风格全局函数）。
 * 注意：运行在 PlayM4 内部线程，不是我们的 decodeLoop 线程。
 */
void CALLBACK streamDecodePlayM4Callback(long nPort,
                                         char *pBuf,
                                         long nSize,
                                         FRAME_INFO *pFrameInfo,
                                         long nReserved1,
                                         long nReserved2)
{
    (void)nReserved1;
    (void)nReserved2;
    auto *self = findByPort(nPort);
    if (self == nullptr) {
        return; // 端口已注销，或尚未 registerPort
    }
    self->onPlayM4Decoded(nPort, pBuf, nSize, pFrameInfo);
}

void StreamDecodeChannel::onPlayM4Decoded(long nPort,
                                          char *pBuf,
                                          long nSize,
                                          void *pFrameInfoVoid)
{
    (void)nPort;
    auto *pFrameInfo = static_cast<FRAME_INFO *>(pFrameInfoVoid);
    if (pBuf == nullptr || nSize <= 0 || pFrameInfo == nullptr) {
        return;
    }

    // 目前只处理这三种常见视频帧；音频等其它类型直接忽略
    if (pFrameInfo->nType != T_YV12 && pFrameInfo->nType != T_RGB32 && pFrameInfo->nType != T_UYVY) {
        return;
    }

    // ★ 这里只拷贝，不做 cvtColor/resize（那些在解码线程 processRawFrame）
    RawFrame raw;
    raw.width = static_cast<int>(pFrameInfo->nWidth);
    raw.height = static_cast<int>(pFrameInfo->nHeight);
    raw.type = static_cast<int>(pFrameInfo->nType);
    raw.stamp = static_cast<unsigned int>(pFrameInfo->nStamp);
    raw.data.assign(reinterpret_cast<unsigned char *>(pBuf),
                   reinterpret_cast<unsigned char *>(pBuf) + nSize);
    enqueueRawFrame(std::move(raw));
}

// ---------------------------------------------------------------------------
// 解码线程：OpenCV 转格式 + 缩放
// ---------------------------------------------------------------------------
void StreamDecodeChannel::processRawFrame(const RawFrame &raw)
{
    if (raw.width <= 0 || raw.height <= 0 || raw.data.empty()) {
        return;
    }

    cv::Mat bgr;

    if (raw.type == T_YV12) {
        // YV12 = Y 平面 + V 平面 + U 平面，总高约为 height * 3/2
        const std::size_t need = static_cast<std::size_t>(raw.width) * raw.height * 3 / 2;
        if (raw.data.size() < need) {
            return;
        }
        // 用外部缓冲构造 Mat（不拷贝像素）；cvtColor 时再写出到 bgr
        /*把 YV12 那块 W×H×1.5 的连续字节，按高 H×1.5、宽 W、单通道 8bit 包成一个 Mat 视图，
        不拷贝数据，方便交给后面的 cvtColor 做 YV12→BGR。*/
        cv::Mat yuv(raw.height + raw.height / 2, raw.width, CV_8UC1,
                    const_cast<unsigned char *>(raw.data.data()));
        cv::cvtColor(yuv, bgr, cv::COLOR_YUV2RGB_YV12);

    } else if (raw.type == T_RGB32) {
        // 海康/Windows 侧常见为 BGRA 四通道
        const std::size_t need = static_cast<std::size_t>(raw.width) * raw.height * 4;
        if (raw.data.size() < need) {
            return;
        }
        cv::Mat bgra(raw.height, raw.width, CV_8UC4,
                     const_cast<unsigned char *>(raw.data.data()));
        cv::cvtColor(bgra, bgr, cv::COLOR_BGRA2RGB);

    } else if (raw.type == T_UYVY) {
        // packed YUV 422，每像素 2 字节
        const std::size_t need = static_cast<std::size_t>(raw.width) * raw.height * 2;
        if (raw.data.size() < need) {
            return;
        }
        cv::Mat uyvy(raw.height, raw.width, CV_8UC2,
                     const_cast<unsigned char *>(raw.data.data()));
        cv::cvtColor(uyvy, bgr, cv::COLOR_YUV2RGB_UYVY);

    } else {
        return;
    }

    if (bgr.empty()) {
        return;
    }

    // 缩放到目标尺寸，保持宽高比，不足部分黑边居中（避免圆形观察窗被拉扁）
    const int targetW = m_outputWidth.load(std::memory_order_acquire);
    const int targetH = m_outputHeight.load(std::memory_order_acquire);
    if (targetW > 0 && targetH > 0
        && (bgr.cols != targetW || bgr.rows != targetH)) {
        const double scale = (std::min)(static_cast<double>(targetW) / bgr.cols,
                                        static_cast<double>(targetH) / bgr.rows);
        int newW = (std::max)(1, static_cast<int>(std::lround(bgr.cols * scale)));
        int newH = (std::max)(1, static_cast<int>(std::lround(bgr.rows * scale)));
        if (newW > targetW) {
            newW = targetW;
        }
        if (newH > targetH) {
            newH = targetH;
        }

        cv::Mat fitted;
        cv::resize(bgr, fitted, cv::Size(newW, newH), 0, 0, cv::INTER_LINEAR);

        cv::Mat canvas(targetH, targetW, fitted.type(), cv::Scalar(0, 0, 0));
        const int x = (targetW - newW) / 2;
        const int y = (targetH - newH) / 2;
        fitted.copyTo(canvas(cv::Rect(x, y, newW, newH)));
        bgr = canvas;
    }

    DecodedFrame out;
    out.width = bgr.cols;
    out.height = bgr.rows;
    out.type = kPixelFormatRgb;          // RGB888，与 Qt QImage::Format_RGB888 一致
    out.stamp = raw.stamp;
    copyMatToVector(bgr, out.data);
    pushDecodedFrame(std::move(out));
}

// ---------------------------------------------------------------------------
// PlayM4 开流 / 关流
// ---------------------------------------------------------------------------
bool StreamDecodeChannel::openPlayM4WithHead(const unsigned char *head, unsigned long size)
{
    closePlayM4(); // 若之前开过，先释放端口

    LONG port = -1;
    if (!PlayM4_GetPort(&port) || port < 0) {
        return false;
    }
    m_playPort = port;

    // 实时流模式（相对文件模式，更适合预览取流）
    if (!PlayM4_SetStreamOpenMode(m_playPort, STREAME_REALTIME)) {
        closePlayM4();
        return false;
    }

    // 系统头打开流；kPlayM4BufPool 是播放库内部源缓冲大小
    if (!PlayM4_OpenStream(m_playPort, const_cast<unsigned char *>(head), size, kPlayM4BufPool)) {
        closePlayM4();
        return false;
    }

    // 注册解码回调；HWND 传 nullptr：不让 PlayM4 自己画窗口，只要解码数据
    if (!PlayM4_SetDecCallBack(m_playPort, streamDecodePlayM4Callback)) {
        closePlayM4();
        return false;
    }
    registerPort(m_playPort, this);

    if (!PlayM4_Play(m_playPort, nullptr)) {
        closePlayM4();
        return false;
    }

    m_streamOpened = true;
    return true;
}

void StreamDecodeChannel::closePlayM4()
{
    if (m_playPort < 0) {
        m_streamOpened = false;
        return;
    }

    // 先从全局表摘掉，避免关流过程中回调再进来
    unregisterPort(m_playPort);
    PlayM4_SetDecCallBack(m_playPort, nullptr);

    if (m_streamOpened) {
        PlayM4_Stop(m_playPort);
        PlayM4_CloseStream(m_playPort);
    }
    PlayM4_FreePort(m_playPort);

    m_playPort = -1;
    m_streamOpened = false;
}

// ---------------------------------------------------------------------------
// 解码线程主循环
// ---------------------------------------------------------------------------
void StreamDecodeChannel::decodeLoop()
{
    while (true) {
        Packet packet;
        bool hasPacket = false;
        RawFrame raw;
        bool hasRaw = false;

        {
            std::unique_lock<std::mutex> lock(m_workMutex);
            // 等到：有码流包，或有原始帧，或收到停止信号
            m_workCv.wait(lock, [this]() {
                return !m_running || !m_packets.empty() || !m_rawFrames.empty();
            });

            // 停止且队列清空 → 退出线程
            if (!m_running && m_packets.empty() && m_rawFrames.empty()) {
                break;
            }

            // 优先喂 PlayM4（保证解码器有数据），否则做 OpenCV
            if (!m_packets.empty()) {
                packet = std::move(m_packets.front());
                m_packets.pop_front();
                hasPacket = true;
            } else if (!m_rawFrames.empty()) {
                raw = std::move(m_rawFrames.front());
                m_rawFrames.pop_front();
                hasRaw = true;
            }
        } // 解锁后再做耗时操作，避免堵住入队

        if (hasPacket) {
            if (packet.type == PacketType::SysHead) {
                // 第一次（或重新）开流
                openPlayM4WithHead(packet.data.data(),
                                   static_cast<unsigned long>(packet.data.size()));
            } else if (m_streamOpened && m_playPort >= 0) {
                // 后续码流送入播放库
                if (!PlayM4_InputData(m_playPort,
                                      packet.data.data(),
                                      static_cast<DWORD>(packet.data.size()))) {
                    const DWORD err = PlayM4_GetLastError(m_playPort);
                    // 源缓冲溢出时清空再继续，避免一直 InputData 失败
                    if (err == PLAYM4_BUF_OVER) {
                        PlayM4_ResetSourceBuffer(m_playPort);
                    }
                }
            }
        }

        if (hasRaw) {
            processRawFrame(raw); // OpenCV 转格式 + 缩放
        }
    }

    closePlayM4();
}
