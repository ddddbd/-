# 海康 HCNetSDK（需自行安装）

本目录的 SDK 二进制和头文件不随仓库分发。请从海康威视官方下载设备网络 SDK（Windows x64），按下面结构放到本文件夹后再编译。

```
ThirdParty/HCNetSDK/
  include/          HCNetSDK.h、plaympeg4.h 等头文件
  lib/              HCNetSDK.lib、HCCore.lib、PlayCtrl.lib
  bin/              HCNetSDK.dll、HCCore.dll、PlayCtrl.dll 等
  bin/HCNetSDKCom/  预览相关插件 dll
```

官方下载一般在「设备网络 SDK」页面，选 Windows 64 位。拷贝时保持上述 `include` / `lib` / `bin` 三级目录即可，工程已通过 `ThirdParty/HCNetSDK.props` 引用此路径。
