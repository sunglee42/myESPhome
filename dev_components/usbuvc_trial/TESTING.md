# UVC trial

獨立測試版本，搭配 `dev_code/camera-uvc-36-trial.yaml` 與 `uvc_trial_web_server`。
來源為本次聊天建立的修正版，不影響 `usbuvc` 名稱。

保留 0.1 fps 網頁串流的 20 秒等待、關閉觀看後持續擷取、快照繞過節流、影像同步與斷線回收修改。
測試選項：480x320 / 1280x720；輸出上限 25 / 15 / 5 / 1 / 0.1 fps；待機 0.1 fps。
25 fps 為輸出上限，取決於原生模式與頻寬。原生擷取使用攝影機預設 FPS。

此版本尚未完成 ESP32 韌體編譯或實機驗證。先測 1 fps 串流、關閉後快照，再測 0.1 fps 至少 30 秒，最後切換解析度與高 FPS。
管理頁 http://裝置IP:555/，串流 :8080/，快照 :8081/。
Wi-Fi 使用 dev_code 同目錄 secrets.yaml 的 wifi_ssid 與 wifi_password。

測試 YAML 透過 GitHub work 分支的 dev_components 下載兩個 trial 元件，無需手動複製元件。
