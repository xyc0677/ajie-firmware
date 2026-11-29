# 国内下载：把固件放到国内对象存储 / Mainland-China downloads

官网（`veradroid.wenjin.jp`）在 Cloudflare 后面，国内访问常常慢或中断；jsDelivr 镜像在国内也不一定稳。想让国内用户稳定下载，办法是把固件放到**国内的对象存储 + CDN**，作为主下载源或镜像之一。
这份文档只写步骤，**不会替你创建任何云资源**；你有账号并决定要做之后，照着做即可。

The main site sits behind Cloudflare, which is often slow or interrupted from mainland China, and the jsDelivr mirrors are not always reliable either. For stable
downloads, put the firmware on a **mainland object store + CDN** as the main source or as one of the mirrors. This file only lists the steps; it creates no cloud resources.

## 1. 先想清楚 / What to decide first

| 问题 | 要点 |
|---|---|
| 域名要不要备案 | 用对象存储**自带的外网域名**（如 `xxx.oss-cn-hangzhou.aliyuncs.com`、`xxx.cos.ap-guangzhou.myqcloud.com`）不需要备案，但有些厂商对这种默认域名做了下载限制（见下）。把**自己的域名**绑到国内 CDN 必须有 **ICP 备案**，个人备案要走厂商的备案流程，通常 10~20 天。 |
| 要不要 HTTPS | 网页刷机必须是 HTTPS 页面；设备下载也必须是 HTTPS 且证书链在设备的证书包里（见第 5 节）。 |
| 要不要 CORS | 网页安装器在浏览器里用 `fetch` 取固件，所以下载地址必须返回 `Access-Control-Allow-Origin`（允许 `https://veradroid.wenjin.jp` 或 `*`）。 |
| 费用 | 固件一版约 6 MB，几百次下载就是 GB 级流量。对象存储存储费几乎可忽略；**外网下行流量**是主要成本，按量计费（约 0.2~0.5 元/GB，各家不同，以官网为准）。可以设预算告警或用资源包。 |
| 放哪个地域 | 选离大多数用户近的地域（华东/华南），CDN 加速域名能进一步改善北方和移动网络。 |

## 2. 三家对比（价格和政策以官网实时为准）/ Comparison (check current prices and policies)

| | 阿里云 OSS | 腾讯云 COS | 七牛云 Kodo |
|---|---|---|---|
| 默认外网域名 | 有，但新账号的默认域名对浏览器**访问文件会被强制下载并有限制**（文档里叫“默认域名限制”），要绑自定义域名 | 有，默认域名可用于下载；新账号有时只给少量免费测试额度 | 新用户有**测试域名**，有效期较短（需要查当前政策），正式用要绑已备案域名 |
| 自定义域名 | 必须 ICP 备案 | 必须 ICP 备案 | 必须 ICP 备案 |
| 跨域（CORS） | 控制台“数据安全 → 跨域设置” | 控制台“安全管理 → 跨域访问 CORS 设置” | 空间设置里的跨域 |
| 适合 | 想用自己的域名做主下载源 | 同左，面向小项目的资源包较多 | 流量小的个人项目 |

提示：个人学习项目最省事的做法是**用同一家的对象存储 + 绑定已备案的域名**；不想备案就只能用厂商默认域名，并确认它允许浏览器 `fetch`（跨域）和 HTTPS 下载，如果被限制就只能放弃这条路。

## 3. 操作步骤（以通用的对象存储为例）/ Steps

1. 注册账号并完成实名认证；选一个地域；新建一个 **公共读** 的存储桶，名字如 `ajie-firmware`。
2. 在存储桶里建目录 `firmware/v<版本>/`，上传这一版的五个文件：`AJie-<版本>-{bootloader,partition-table,app,otadata,assets}.bin`（来自 `dist/`）。不要上传 `.pem` 等私钥。
3. 在存储桶的 **跨域设置（CORS）** 里添加一条规则：来源 `https://veradroid.wenjin.jp`（想宽松就写 `*`），允许方法 `GET`、`HEAD`，允许头 `*`，暴露头 `ETag`。
4. （可选）开启 **CDN 加速** 并绑定自己的已备案域名，例如 `dl.example.cn`，在 CDN 上开 HTTPS 证书（厂商一般提供免费证书）。
5. 验证（任选一台国内网络的电脑或手机）：

   ```bash
   curl -I -H "Origin: https://veradroid.wenjin.jp" https://<你的下载域名>/firmware/v<版本>/AJie-<版本>-partition-table.bin
   # 要看到 200、Content-Length: 3072、Access-Control-Allow-Origin
   ```

6. 把下载前缀记下来，比如 `https://dl.example.cn/firmware/v<版本>`，下面两处要用。

## 4. 接进发布流程 / Wiring it into the release flow

**网页安装器（浏览器）**：官网页面的“检测线路”脚本里有一张线路表（`LINES`）。加一条线路即可，每条是 `{ id, name, base }`，`base` 必须以 `/` 结尾，文件名 `AJie-<版本>-partition-table.bin` 等会自动接在后面：

```js
{ id: 'cn-oss', name: '国内对象存储', base: 'https://dl.example.cn/firmware/v' + VER + '/' },
```

放在表的靠前位置，脚本会实测每条线路并自动选最快的。官网还有两份固定的镜像安装清单 `static/ajie/manifest-mirror-a.json`、`manifest-mirror-b.json`，想再加一份，就按 `tools/release/site_rules.py` 里生成它们的函数加一个主机名。

**设备在线更新**：`update.json` 里 `app` 和 `assets` 各有 `"mirrors"`，设备在主地址失败时依次换用。用 `tools/make_update_manifest.py` 的 `--mirror-base` 加一个前缀（文件名自动追加，可重复）：

```bash
python3 tools/make_update_manifest.py --ver <版本> \
  --mirror-base https://dl.example.cn/firmware/v<版本> \
  --mirror-base https://cdn.jsdmirror.com/gh/xyc0677/ajie-firmware-dist@v<版本> \
  --mirror-base https://gcore.jsdelivr.net/gh/xyc0677/ajie-firmware-dist@v<版本>
```

每个文件最多收 3 个镜像（`AJ_UPD_MAX_MIRRORS`），多的会被忽略；顺序就是设备尝试的顺序，国内对象存储放最前面。**如果你把清单也放在对象存储上**，在设备端 `ajie_update.h` 里可以把它加为备用清单地址（`AJ_UPDATE_MIRROR_MANIFEST_*`），再重新发版。

清单一旦签名（见 `docs/RELEASE.md` 的“更新清单签名”），镜像地址不在被签名范围内，换镜像不需要重新签名；文件内容由清单里的 `sha256` 保护。

## 5. 设备的证书包 / Certificates on the device

设备用 ESP-IDF 的完整证书包验证 HTTPS（约 145 个根证书）。国内云厂商通常使用 DigiCert、GlobalSign、Sectigo（USERTrust）、Let's Encrypt（ISRG）或 TrustAsia 等签发的证书；换成新的下载域名前，用下面的命令看证书链顶端是哪个根证书，并确认它在证书包里：

```bash
echo | openssl s_client -connect <你的下载域名>:443 -servername <你的下载域名> -showcerts 2>/dev/null | grep -E "s:|i:"
```

证书包的清单在 ESP-IDF 的 `components/mbedtls/esp_crt_bundle/` 里；如果顶端根证书不在，需要在固件里额外内置，或换一个根证书在包里的证书。

## 6. 需要你确认的事 / Things only you can decide

- 要不要备案、用谁家的存储、预算多少；
- 下载域名是否对公众公开（公开就要考虑盗刷流量，建议开防盗链、设流量上限和告警）；
- 固件是否可以放在国内服务器上：固件里含按 Apache-2.0 和各开源许可分发的第三方内容，随固件分发时请同时提供源码仓库地址和许可信息（页面里已有，对象存储里可以放一个 `README.txt`）。
