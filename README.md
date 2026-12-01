# ESPhome
my ESPhome yaml files from my e-2-nomy channel: https://www.youtube.com/c/e2nomy/ 

## sunglee42 提交的 YAML

| 檔案 | 簡易功能 |
| --- | --- |
| [`dev_code/usbuvc_s3_enumerate.yaml`](dev_code/usbuvc_s3_enumerate.yaml) | ESP32-S3 的 USB UVC 攝影機診斷設定。透過 UART0 日誌查看 USB 描述符和攝影機支援的影像格式、解析度與幀率。診斷過程只做 USB 枚舉，無須啟動影像串流。 |
| [`dev_components/usbuvc_version/example.yaml`](dev_components/usbuvc_version/example.yaml) | ESP32-S3 的 USB UVC 人臉偵測範例。以 480 × 320、15 FPS 擷取 MJPEG，每 10 秒用 ESP-DL 執行人臉偵測，並透過日誌和文字感測器輸出結果摘要。範例也定義了用於啟動、停止及手動觸發推論的按鈕。 |
| [`dev_components/usbuvc_version/_vendor/esp-dl/idf_component.yml`](dev_components/usbuvc_version/_vendor/esp-dl/idf_component.yml) | 隨附 ESP-DL 3.3.2 的 ESP-IDF 元件清單，宣告支援的晶片、ESP-IDF 版本和 JPEG、FFT、DSP 相依套件，用於建置推論元件。 |
| [dev_code/robopeak_usb_display.yaml](dev_code/robopeak_usb_display.yaml) | ESP32-S3 透過 USB OTG 在 RoboPeak 320 × 240 螢幕顯示圖片與循環畫格。[使用說明](dev_components/robopeak_display/README.md) · [測試色卡韌體](firmwares/robopeak_display/robopeak-s3.factory.bin) |
