#include "EncoderSdk.h"

#include <cstdio>
#include <cstring>
#include <string>

static int g_fails = 0;

static void expect(bool cond, const char *name)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL %s\n", name);
        ++g_fails;
    } else {
        std::printf("PASS %s\n", name);
    }
}

int main()
{
    EncoderHandle handle = Encoder_Create();
    expect(handle != nullptr, "create");

    expect(Encoder_Login(nullptr, nullptr) != 0, "login_null_handle");
    expect(Encoder_IsConnected(handle) == 0, "not_connected_before_login");

    EncoderLoginParam emptyIp = {};
    emptyIp.ip = "";
    emptyIp.port = 8000;
    emptyIp.username = "admin";
    emptyIp.password = "12345678";
    emptyIp.channel1 = 1;
    emptyIp.channel2 = 2;
    expect(Encoder_Login(handle, &emptyIp) != 0, "login_empty_ip_fails");
    expect(Encoder_IsConnected(handle) == 0, "still_not_connected");

    char err[256] = {};
    expect(Encoder_GetLastError(handle, err, static_cast<int>(sizeof(err))) == 0,
           "get_error_ok");
    expect(std::strstr(err, "IP") != nullptr, "error_mentions_ip");

    expect(Encoder_StartPreview(nullptr, nullptr) != 0, "preview_null_handle");
    expect(Encoder_IsPreviewing(handle) == 0, "not_previewing_before_start");
    expect(Encoder_StartPreview(handle, nullptr) != 0, "preview_null_windows");

    EncoderPreviewWindows windows = {};
    windows.hwnd1 = reinterpret_cast<void *>(1);
    windows.hwnd2 = reinterpret_cast<void *>(2);
    windows.width1 = 960;
    windows.height1 = 540;
    windows.width2 = 960;
    windows.height2 = 540;
    expect(Encoder_StartPreview(handle, &windows) != 0, "preview_without_login_fails");
    expect(Encoder_IsPreviewing(handle) == 0, "still_not_previewing");

    char previewErr[256] = {};
    expect(Encoder_GetLastError(handle, previewErr, static_cast<int>(sizeof(previewErr))) == 0,
           "preview_error_ok");
    expect(std::strstr(previewErr, "登录") != nullptr, "preview_error_mentions_login");

    expect(Encoder_StopPreview(handle) == 0, "stop_preview_ok");

    expect(Encoder_CaptureJpeg(nullptr, 0, "shot.jpg") != 0, "jpeg_null_handle");
    expect(Encoder_CaptureJpeg(handle, 0, nullptr) != 0, "jpeg_null_filename");
    expect(Encoder_CaptureJpeg(handle, 2, "shot.jpg") != 0, "jpeg_bad_channel");
    expect(Encoder_CaptureJpeg(handle, 0, "shot.jpg") != 0, "jpeg_without_login_fails");

    char jpegErr[256] = {};
    expect(Encoder_GetLastError(handle, jpegErr, static_cast<int>(sizeof(jpegErr))) == 0,
           "jpeg_error_ok");
    expect(std::strstr(jpegErr, "截图") != nullptr, "jpeg_error_mentions_capture");

    expect(Encoder_Logout(handle) == 0, "logout_ok");
    Encoder_Destroy(handle);
    expect(Encoder_IsConnected(nullptr) == 0, "null_not_connected");
    expect(Encoder_IsPreviewing(nullptr) == 0, "null_not_previewing");

    return g_fails == 0 ? 0 : 1;
}
