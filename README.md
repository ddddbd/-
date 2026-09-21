# 编码器预览客户端（EncoderUI）

海康编码器双通道预览工具。前端在 `Widget`，后端在 `data`。可通过下拉框切换两种通讯结构：

- **新版结构**：`NET_DVR_RealPlay_V40`，SDK 直接画到窗口
- **旧版结构**：`NET_DVR_RealPlay_V30` 回调取流，PlayM4 解码，OpenCV 转格式后由前端显示

支持登录、预览、按通道缩放、JPEG 截图。

## 环境

- Windows 10/11 x64
- Visual Studio 2019（MSVC v142）
- Qt 5.14.2（`msvc2017_64`）
- VS 扩展：**Qt Visual Studio Tools**
- 海康设备网络 SDK（Windows x64），需自行安装，见下文

工程里 Qt 路径默认是：

```
D:\Qt\5.14.2\msvc2017_64
```

若本机 Qt 不在这个位置，打开 `EncoderUI.vcxproj`，改两处 `QtInstall`。

OpenCV 4.10.0 的 Release 库已放在 `ThirdParty/OpenCV`。Debug 版 OpenCV dll 未入库（超过 GitHub 单文件 100MB 限制），只编 Debug 时需自行补：

```
ThirdParty/OpenCV/x64/vc16/bin/opencv_world4100d.dll
ThirdParty/OpenCV/x64/vc16/lib/opencv_world4100d.lib
```

## 自行安装海康 SDK

海康 HCNetSDK 不随本仓库分发，请从海康威视官网下载 **设备网络 SDK（Windows 64 位）**，解压后按下面结构放到工程里：

```
ThirdParty/HCNetSDK/
  include/          HCNetSDK.h、plaympeg4.h 等
  lib/              HCNetSDK.lib、HCCore.lib、PlayCtrl.lib
  bin/              HCNetSDK.dll、HCCore.dll、PlayCtrl.dll 等
  bin/HCNetSDKCom/  预览插件 dll
```

官方 SDK 的 `inc` / `lib` / `dll` 目录名可能不同，拷过来时改成上面的 `include` / `lib` / `bin` 即可。更详细的说明见 `ThirdParty/HCNetSDK/README.md`。

未放好 SDK 时工程无法链接、无法运行预览。

## 二次开发接口（EncoderSdk）

给其他程序调用的 C ABI 动态库，不依赖 Qt。工程在 `EncoderSdk/`，和 EncoderUI 在同一个解决方案里。

编 **Release | x64** 后，二次开发需要这些文件：

- `EncoderSdk/EncoderSdk.h`
- `x64/Release/EncoderSdk.lib`
- `x64/Release/EncoderSdk.dll`
- 同目录下的海康运行库（`HCNetSDK.dll`、`HCCore.dll`、`PlayCtrl.dll`、`HCNetSDKCom\`）

调用顺序：`Encoder_Create` → `Encoder_Login` → `Encoder_StartPreview` → `Encoder_CaptureJpeg`（可选）→ `Encoder_StopPreview` → `Encoder_Logout` → `Encoder_Destroy`。

预览窗口由调用方创建，把两个 `HWND` 传给 `Encoder_StartPreview`。返回 `0` 成功，失败用 `Encoder_GetLastError` 取 UTF-8 说明。

最小示例工程：`EncoderSdk/EncoderSdkTest.vcxproj`（控制台测试，不连真实设备也能跑参数校验）。

## 用 VS2019 编译

1. 按上一节放好海康 SDK
2. 安装 Qt Visual Studio Tools，并添加 Qt 版本 `D:\Qt\5.14.2\msvc2017_64`
3. 打开 `EncoderUI.sln`
4. 配置选 **Release | x64**
5. 生成

输出：`x64/Release/EncoderUI.exe`

## 安装包

脚本：`InstallPackage/EncoderUI.iss`  
本机 Inno Setup：`E:\Inno Setup\ISCC.exe`

```bat
"E:\Inno Setup\ISCC.exe" "InstallPackage\EncoderUI.iss"
```

日常改代码后更新：重新编 Release，再用上面命令生成新的 `EncoderUI-Setup.exe`。已安装的电脑也可以只覆盖 `EncoderUI.exe`。

## 目录

```
Widget/          前端（MainWindow、VideoPanel）
data/            后端（IEncoderClient、新旧结构、解码管道）
EncoderSdk/      二次开发 DLL（C 接口：登录 / 预览 / 截图）
ThirdParty/      OpenCV（已入库）；HCNetSDK（需自行安装）
InstallPackage/  Inno Setup 脚本
```

截图默认保存在程序目录下的 `Photos` 文件夹。
