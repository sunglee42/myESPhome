# ESP32-S3 透過 OTG 顯示圖片

適用於 RoboPeak／DFRobot 2.8 吋 320 × 240 USB 顯示器（VID FCCF、PID A001）。使用 ESPHome 2026.10.2、ESP-IDF 與 ESP32-S3 原生 USB Host。兩份範例預設 N16R8（16 MB Flash、8 MB 八線 PSRAM，80 MHz）。N32 請依板卡確認 Flash 介面與 PSRAM 型號，再將 `flash_size` 改為 `32MB` 並重新編譯。圖片隨韌體寫入，元件從快閃記憶體讀取圖片，透過 4 KiB USB 傳輸緩衝區送出。

## 第一次測試

下載單一檔案 `dev_code/robopeak_usb_display.yaml`，在存放 YAML 的目錄執行下列命令，把序列埠換成開發板的實際埠名。

```sh
esphome run robopeak_usb_display.yaml --device /dev/ttyUSB0
```

用板子的 USB-UART 埠燒錄與看 UART0 日誌，再將已供電的螢幕接到原生 OTG 埠。若兩種功能共用一個插座，燒錄後換接螢幕，另用 UART0 看日誌。預期先看到 `USB FCCF:A001` 和 `Display ready`，第一張圖為紅、綠、藍、白四欄及黃色外框。日誌中的 `Frame 0 sent` 表示 USB 傳輸完成。拔插螢幕後，播放清單會從第一張重新開始。

## 換圖和播放短動畫

將 YAML 的 `image.file` 改為自己的 320 × 240 PNG 直連網址，重新編譯並燒錄。小圖靠左上顯示，空白處填黑，大圖超出範圍的部分會裁掉。

短片可以先用 FFmpeg 擷取少量畫格。以下在專案根目錄執行，取前一秒的兩幀。

```sh
ffmpeg -i clip.mp4 -t 1 -vf 'fps=2,scale=320:240:force_original_aspect_ratio=decrease,pad=320:240:(ow-iw)/2:(oh-ih)/2' dev_code/robopeak/clip-%02d.png
```

將兩張 PNG 上傳到可直接讀取的 HTTPS 網址。以下網址假設你已將畫格上傳至此儲存庫的 `work` 分支。將範例 YAML 的 `image`、`robopeak_display` 兩區換成以下內容，重新編譯燒錄，就會循環播放。

```yaml
image:
  - platform: file
    file: https://raw.githubusercontent.com/sunglee42/myESPhome/work/dev_code/robopeak/clip-01.png
    id: clip_01
    type: RGB565
  - platform: file
    file: https://raw.githubusercontent.com/sunglee42/myESPhome/work/dev_code/robopeak/clip-02.png
    id: clip_02
    type: RGB565

robopeak_display:
  frames: [clip_01, clip_02]
  frame_interval: 200ms
```

每幀的停留時間從該幀 USB 傳送完成後開始計算。每張全尺寸 RGB565 圖片佔用約 150 KiB 的韌體空間，適合短循環。此版本的輸入是內嵌圖片序列，功能範圍不含 MP4 即時解碼、網路投放或音訊。


## 更新速度與實測

兩份 YAML 的多幀播放間隔為 16 ms，從一張圖傳完後才開始計時。單張靜態圖每次送完後至少間隔一秒再刷新；觸控切換會優先重畫。純色預覽使用 3 bytes 的 FILL 指令，返回色卡才需要傳整張圖片。圖片仍使用原有 BITBLT 格式。

用 UART0 的 DEBUG 日誌查看 `Frame 0 sent in … ms`。這是 ESP32 從開始提交該幀到處理 USB 完成事件的時間。測量多幀播放率時，取連續多筆完成日誌的時間戳，以完成間隔數除以總秒數。實際面板顯示延遲需在螢幕上觀察。

## 四色觸控相框

下載 [robopeak_photoframe.yaml](../../dev_code/robopeak_photoframe.yaml)。首次安裝前，在 ESPHome 的 secrets.yaml 設定 wifi_ssid、wifi_password、api_encryption_key（32 bytes 的 Base64 金鑰）。把裝置加入 Home Assistant 的 ESPHome 整合後，編輯 Red、Green、Blue、White Photo URL 四個文字實體。貼上 ESP32 可直接存取的圖片網址後送出，裝置會下載並更新該色欄，無須再燒錄。建議使用 4:3 的 PNG 或一般 JPEG，最長網址為 255 字元。

網址會保存於裝置，圖片緩存在 RAM。重新開機或 Wi-Fi 重新連線時會重新下載。圖片尚未載入時該色欄預覽為黑色，再點一下可回到色卡。失敗時可在日誌查看色欄名稱並重新送出網址。

## 雙來源 MJPEG 直播

下載 [robopeak_mjpeg.yaml](../../dev_code/robopeak_mjpeg.yaml)，在 ESPHome secrets.yaml 設定 wifi_ssid、wifi_password、api_encryption_key。燒錄後，在 Home Assistant 裝置頁填入「MJPEG Stream 1 URL」和「MJPEG Stream 2 URL」。開機選第一路；每按一下螢幕切換一次，按住不連續切換。兩個網址會保存，重新輸入目前來源的網址便會重新連線。

請提供可直接 HTTP GET 的 HTTP(S) MJPEG 串流，攝影機設定建議從 320 × 240 baseline JPEG 開始。播放器在持續連線中逐張解碼，畫面縮放至 320 × 240，USB 忙碌時優先顯示最新完成的一幀。每張壓縮 JPEG 上限 256 KiB，輸入最高 1920 × 1080；實際更新率取決於來源解析度、網路與 USB。連線失敗會重試，等待期間保留上一幀。RTSP、HLS 與播放器網頁需要先轉成 MJPEG 直連網址。
