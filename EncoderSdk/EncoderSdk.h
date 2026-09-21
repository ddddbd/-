#pragma once

#ifdef ENCODERSDK_EXPORTS
#define ENCODERSDK_API __declspec(dllexport)
#else
#define ENCODERSDK_API __declspec(dllimport)
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef void *EncoderHandle;

typedef struct EncoderLoginParam {
    const char *ip;
    int port;
    const char *username;
    const char *password;
    int channel1;
    int channel2;
} EncoderLoginParam;

ENCODERSDK_API const char *Encoder_GetVersion(void);

ENCODERSDK_API EncoderHandle Encoder_Create(void);
ENCODERSDK_API void Encoder_Destroy(EncoderHandle handle);

/* 同步登录。0 成功，非 0 失败。失败原因见 Encoder_GetLastError。 */
ENCODERSDK_API int Encoder_Login(EncoderHandle handle, const EncoderLoginParam *param);
ENCODERSDK_API int Encoder_Logout(EncoderHandle handle);

/* 同步预览。调用方创建窗口，把 HWND 填进 hwnd1 / hwnd2。0 成功，非 0 失败。 */
typedef struct EncoderPreviewWindows {
    void *hwnd1;
    void *hwnd2;
    int width1;
    int height1;
    int width2;
    int height2;
} EncoderPreviewWindows;

ENCODERSDK_API int Encoder_StartPreview(EncoderHandle handle, const EncoderPreviewWindows *windows);
ENCODERSDK_API int Encoder_StopPreview(EncoderHandle handle);

ENCODERSDK_API int Encoder_IsConnected(EncoderHandle handle);
ENCODERSDK_API int Encoder_IsPreviewing(EncoderHandle handle);

/* channelIndex: 0=通道1, 1=通道2。filename 为 JPEG 保存路径。0 成功，非 0 失败。 */
ENCODERSDK_API int Encoder_CaptureJpeg(EncoderHandle handle, int channelIndex, const char *filename);

/* 把 UTF-8 错误信息写入 buf。0 成功，非 0 失败。 */
ENCODERSDK_API int Encoder_GetLastError(EncoderHandle handle, char *buf, int bufSize);

#ifdef __cplusplus
}
#endif
