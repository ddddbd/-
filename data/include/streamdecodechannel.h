#ifndef STREAMDECODECHANNEL_H
#define STREAMDECODECHANNEL_H

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>


/*
 * ============================================================================
 * StreamDecodeChannel —— 单路「取流 → 解码 → 转格式/缩放」管道
 * ============================================================================
 *
 * 设计目标（旧版结构）：
 *   不把 HWND 交给海康 SDK 画图，而是自己拿编码码流，自己解码、自己处理图像。
 *
 * 线程与数据流（非常重要）：
 *
 *   [海康 SDK 取流回调线程]                [本类解码线程 m_decodeThread]
 *   onRealData / enqueueFromSdk
 *        │ 拷贝 Packet 入队（满则丢旧）
 *        ▼
 *   m_packets  ─────────────────────────►  PlayM4_InputData / OpenStream
 *                                              │
 *                                              │ PlayM4 内部解码
 *                                              ▼
 *   [PlayM4 解码回调线程]
 *   onPlayM4Decoded
 *        │ 拷贝 RawFrame 入队（满则丢旧）—— 这里绝不能做 OpenCV
 *        ▼
 *   m_rawFrames ────────────────────────►  OpenCV cvtColor + resize
 *                                              │
 *                                              ▼
 *                                         m_frames（BGR 成品帧）
 *                                              │
 *                                         takeLatestFrame() ← UI/业务线程取最新帧
 *
 * 为什么 OpenCV 不放在 PlayM4 回调里？
 *   PlayM4 回调属于播放库线程，阻塞会导致解码积压、花屏甚至断流。
 *   所以回调只做「拷贝 + 入队」，重活放到我们自己的解码线程。
 */
class StreamDecodeChannel
{
public:
    // 本类对外输出的像素格式标记：处理后固定为连续 RGB888
    // 使用 RGB（而非 BGR）是因为 Qt 的 QImage::Format_RGB888 在所有 Qt5 版本都可用，
    // 避免旧版 Qt 没有 Format_BGR888 导致颜色通道错乱。
    static constexpr int kPixelFormatRgb = 1001;

    // 海康 RealPlay 回调里常见的两种数据类型
    enum class PacketType {
        SysHead = 1,     // NET_DVR_SYSHEAD：系统头，用于 PlayM4_OpenStream
        StreamData = 2   // NET_DVR_STREAMDATA：后续编码码流，喂给 PlayM4_InputData
    };

    // 码流包（从 HCNetSDK RealPlay 回调拷贝而来）
    struct Packet {
        PacketType type = PacketType::StreamData;
        std::vector<unsigned char> data; // 必须拷贝：回调返回后 SDK 缓冲区可能失效
    };

    // PlayM4 解出的「原始帧」（尚未 OpenCV 处理）
    struct RawFrame {
        int width = 0;
        int height = 0;
        int type = 0;              // PlayM4 帧类型：T_YV12 / T_RGB32 / T_UYVY
        unsigned int stamp = 0;    // 时间戳（毫秒，来自 FRAME_INFO::nStamp）
        std::vector<unsigned char> data;
    };

    // OpenCV 处理后的成品帧（始终 RGB888，连续内存）
    struct DecodedFrame {
        int width = 0;
        int height = 0;
        int type = kPixelFormatRgb;
        unsigned int stamp = 0;
        std::vector<unsigned char> data; // 大小 = width * height * 3
    };

    // channelIndex：逻辑通道号（0 / 1），仅用于标识，不等于设备通道号
    explicit StreamDecodeChannel(int channelIndex);
    ~StreamDecodeChannel();

    StreamDecodeChannel(const StreamDecodeChannel &) = delete;
    StreamDecodeChannel &operator=(const StreamDecodeChannel &) = delete;

    // 启动/停止解码线程；start 内部会先 stop，保证可重复调用
    void start();
    void stop();

    // 设置 OpenCV 缩放目标尺寸。运行中可动态修改，后续 processRawFrame 立即生效。
    // width/height 任一 <=0：只转格式，不缩放，保持原始分辨率。
    void setOutputSize(int width, int height);
    int outputWidth() const { return m_outputWidth.load(); }
    int outputHeight() const { return m_outputHeight.load(); }

    // 供 HikEncoderClientOld::onRealData 调用（SDK 取流回调线程）
    // 只做：识别类型 → 拷贝 → 入码流队列 → 唤醒解码线程
    void enqueueFromSdk(unsigned long dataType,
                        const unsigned char *buffer,
                        unsigned long bufSize);

    // 取「最新」一帧 BGR；若队列有多帧，旧帧全部丢弃（实时预览优先低延迟）
    bool takeLatestFrame(DecodedFrame &out);

    // PlayM4 解码回调入口（PlayM4 线程调用）：只拷贝原始帧入队
    void onPlayM4Decoded(long nPort, char *pBuf, long nSize, void *pFrameInfo);

    int channelIndex() const { return m_channelIndex; }
    std::uint64_t droppedPacketCount() const { return m_droppedPackets.load(); }
    std::uint64_t droppedRawFrameCount() const { return m_droppedRawFrames.load(); }
    std::uint64_t decodedFrameCount() const { return m_decodedFrames.load(); }
    std::uint64_t queuedPacketCount() const;

private:
    // 解码线程主循环：优先喂 PlayM4，其次做 OpenCV
    void decodeLoop();

    // 用系统头打开 PlayM4 流：GetPort → SetStreamOpenMode → OpenStream → SetDecCallBack → Play
    bool openPlayM4WithHead(const unsigned char *head, unsigned long size);
    void closePlayM4();

    void enqueueRawFrame(RawFrame &&frame);
    void processRawFrame(const RawFrame &raw);   // OpenCV：转 BGR + 缩放
    void pushDecodedFrame(DecodedFrame &&frame);

    // 队列上限：实时场景宁可丢旧，也不让延迟无限涨
    static constexpr std::size_t kMaxPacketQueue = 60;     // 编码码流包
    static constexpr std::size_t kMaxRawFrameQueue = 4;    // PlayM4 原始帧
    static constexpr std::size_t kMaxFrameQueue = 2;       // BGR 成品帧
    static constexpr unsigned long kPlayM4BufPool = 5u * 1024u * 1024u; // PlayM4 源缓冲池

    const int m_channelIndex;
    std::atomic<int> m_outputWidth{960};   // 解码后 OpenCV 缩放目标宽度（运行时动态修改）
    std::atomic<int> m_outputHeight{540};  // 解码后 OpenCV 缩放目标高度

    // 码流包队列 + 原始帧队列 共用一把锁/条件变量，解码线程统一等待
    mutable std::mutex m_workMutex;
    std::condition_variable m_workCv;
    std::deque<Packet> m_packets;
    std::deque<RawFrame> m_rawFrames;
    bool m_running = false;
    std::thread m_decodeThread;

    long m_playPort = -1;      // PlayM4 端口号，-1 表示未申请
    bool m_streamOpened = false;

    // 成品帧队列（与工作队列分开锁，避免 UI 取帧和喂流互相长时间阻塞）
    mutable std::mutex m_frameMutex;
    std::deque<DecodedFrame> m_frames;

    std::atomic<std::uint64_t> m_droppedPackets{0};
    std::atomic<std::uint64_t> m_droppedRawFrames{0};
    std::atomic<std::uint64_t> m_decodedFrames{0};
};

#endif
