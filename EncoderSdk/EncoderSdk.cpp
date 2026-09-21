#include "EncoderSdk.h"

#include "hikencoderclient.h"

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

namespace {

struct EncoderSession {
    std::unique_ptr<IEncoderClient> client;
    std::string overlayError;
};

EncoderSession *asSession(EncoderHandle handle)
{
    return static_cast<EncoderSession *>(handle);
}

void clearOverlay(EncoderSession *session)
{
    if (session != nullptr) {
        session->overlayError.clear();
    }
}

void setOverlay(EncoderSession *session, const std::string &error)
{
    if (session != nullptr) {
        session->overlayError = error;
    }
}

std::string safeText(const char *text)
{
    return text ? std::string(text) : std::string();
}

template <typename Start>
bool waitBoolResult(Start start)
{
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    bool ok = false;

    start([&](bool success, const std::string &) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            ok = success;
            done = true;
        }
        cv.notify_one();
    });

    std::unique_lock<std::mutex> lock(mutex);
    cv.wait(lock, [&]() { return done; });
    return ok;
}

int copyError(const std::string &error, char *buf, int bufSize)
{
    if (buf == nullptr || bufSize <= 0) {
        return -1;
    }

    const size_t n = (std::min)(error.size(), static_cast<size_t>(bufSize - 1));
    if (n > 0) {
        std::memcpy(buf, error.data(), n);
    }
    buf[n] = '\0';
    return 0;
}

} // namespace

const char *Encoder_GetVersion(void)
{
    return "0.4.0";
}

EncoderHandle Encoder_Create(void)
{
    try {
        auto session = std::make_unique<EncoderSession>();
        session->client = std::make_unique<HikEncoderClient>();
        return session.release();
    } catch (...) {
        return nullptr;
    }
}

void Encoder_Destroy(EncoderHandle handle)
{
    delete asSession(handle);
}

int Encoder_Login(EncoderHandle handle, const EncoderLoginParam *param)
{
    EncoderSession *session = asSession(handle);
    if (session == nullptr || session->client == nullptr || param == nullptr) {
        return -1;
    }
    clearOverlay(session);

    IEncoderClient::LoginParam loginParam;
    loginParam.ip = safeText(param->ip);
    loginParam.port = param->port;
    loginParam.username = safeText(param->username);
    loginParam.password = safeText(param->password);
    if (param->channel1 > 0) {
        loginParam.channel1 = param->channel1;
    }
    if (param->channel2 > 0) {
        loginParam.channel2 = param->channel2;
    }

    return waitBoolResult([&](IEncoderClient::ResultCallback callback) {
        session->client->loginAsync(loginParam, std::move(callback));
    }) ? 0 : -1;
}

int Encoder_Logout(EncoderHandle handle)
{
    EncoderSession *session = asSession(handle);
    if (session == nullptr || session->client == nullptr) {
        return -1;
    }
    clearOverlay(session);
    return waitBoolResult([&](IEncoderClient::ResultCallback callback) {
        session->client->logoutAsync(std::move(callback));
    }) ? 0 : -1;
}

int Encoder_StartPreview(EncoderHandle handle, const EncoderPreviewWindows *windows)
{
    EncoderSession *session = asSession(handle);
    if (session == nullptr || session->client == nullptr || windows == nullptr) {
        return -1;
    }
    clearOverlay(session);

    IEncoderClient::PreviewWindows preview;
    preview.channel1.hwnd = windows->hwnd1;
    preview.channel2.hwnd = windows->hwnd2;
    if (windows->width1 > 0) {
        preview.channel1.width = windows->width1;
    }
    if (windows->height1 > 0) {
        preview.channel1.height = windows->height1;
    }
    if (windows->width2 > 0) {
        preview.channel2.width = windows->width2;
    }
    if (windows->height2 > 0) {
        preview.channel2.height = windows->height2;
    }

    return waitBoolResult([&](IEncoderClient::ResultCallback callback) {
        session->client->startPreviewAsync(preview, std::move(callback));
    }) ? 0 : -1;
}

int Encoder_StopPreview(EncoderHandle handle)
{
    EncoderSession *session = asSession(handle);
    if (session == nullptr || session->client == nullptr) {
        return -1;
    }
    clearOverlay(session);
    return waitBoolResult([&](IEncoderClient::ResultCallback callback) {
        session->client->stopPreviewAsync(std::move(callback));
    }) ? 0 : -1;
}

int Encoder_CaptureJpeg(EncoderHandle handle, int channelIndex, const char *filename)
{
    EncoderSession *session = asSession(handle);
    if (session == nullptr || session->client == nullptr) {
        return -1;
    }
    clearOverlay(session);

    if (channelIndex != 0 && channelIndex != 1) {
        setOverlay(session, u8"截图通道号无效");
        return -1;
    }
    if (filename == nullptr || filename[0] == '\0') {
        setOverlay(session, u8"截图文件名无效");
        return -1;
    }

    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    IEncoderClient::JpegCaptureResult result;

    session->client->captureJpegAsync(channelIndex, filename,
                                      [&](const IEncoderClient::JpegCaptureResult &captured) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            result = captured;
            done = true;
        }
        cv.notify_one();
    });

    std::unique_lock<std::mutex> lock(mutex);
    cv.wait(lock, [&]() { return done; });

    if (!result.success) {
        setOverlay(session, result.message);
        return -1;
    }
    return 0;
}

int Encoder_IsConnected(EncoderHandle handle)
{
    EncoderSession *session = asSession(handle);
    if (session == nullptr || session->client == nullptr) {
        return 0;
    }
    return session->client->isConnected() ? 1 : 0;
}

int Encoder_IsPreviewing(EncoderHandle handle)
{
    EncoderSession *session = asSession(handle);
    if (session == nullptr || session->client == nullptr) {
        return 0;
    }
    return session->client->isPreviewing() ? 1 : 0;
}

int Encoder_GetLastError(EncoderHandle handle, char *buf, int bufSize)
{
    EncoderSession *session = asSession(handle);
    if (session == nullptr || session->client == nullptr) {
        return -1;
    }
    if (!session->overlayError.empty()) {
        return copyError(session->overlayError, buf, bufSize);
    }
    return copyError(session->client->lastError(), buf, bufSize);
}
