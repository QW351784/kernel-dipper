# Dipper 可复现构建用公开开发签名密钥

`dipper-dev-signing.pem` 是本仓库公开提交的**非机密开发/测试密钥**（RSA 2048，自签证书，CN=`Mi8 Dipper public reproducible-build key`）：

- 用途：让 `CONFIG_MODULE_SIG=y` + `CONFIG_MODULE_SIG_ALL=y` 的构建在 GitHub Actions 上每次生成相同的 `Image` 和 `gki_probe.ko`，不因 runner 临时生成随机签名密钥而改变哈希。
- 安全边界：私钥公开可见，而且当前 `CONFIG_MODULE_SIG_FORCE` **未开启**；因此它不提供防篡改/模块来源认证能力。任何拿到仓库的人都能签出被本内核接受的模块。
- 如未来要启用 `MODULE_SIG_FORCE=y` 或发布正式签名，应改用仓库外或 Secret 管理的私钥重新构建，不要继续使用本目录的公开测试密钥。
- 证书 SHA-256 指纹：`1F:B9:C5:24:45:C3:2A:A5:34:E4:5E:56:3C:DA:E4:B1:A2:BB:75:AF:07:A2:22:C7:BE:8B:B1:3E:7A:3D:9F:2D`。
