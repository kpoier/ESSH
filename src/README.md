# 原始碼

- `main.cpp` 是 `essh` 的程式入口。它依照呼叫方式選擇互動式終端機或直接啟動 OpenSSH，並回傳 OpenSSH 的結束碼。啟動器本身的錯誤會寫到標準錯誤串流。
- `ssh_mode.cpp` 和 `ssh_mode.hpp` 判斷 SSH 參數是否要求互動式 Shell，並擷取檔案傳輸用的主機與連線參數。OpenSSH 登入仍使用原始命令列。
- `escape_input.cpp` 和 `escape_input.hpp` 處理本地 Escape。每個互動工作階段使用一個 `EscapeInput`，以 `append()` 餵入各段終端輸入。它辨識 `~h`、`~p`、`~u`、`~d`、Win32 鍵盤事件與 bracketed paste 邊界，並將其餘輸入寫入轉送緩衝區。
- `remote_directory.cpp` 和 `remote_directory.hpp` 辨識空白 Bash 提示行、擷取 OSC 7 回覆並解碼絕對路徑。`DirectoryQuery` 記錄查詢進度與逾時狀態，`DirectoryEchoTail` 辨識回覆後才出現的查詢指令尾端，`display_remote_directory()` 轉義顯示用的控制字元。
- [`platform/`](platform/README.md) 放置 Windows OpenSSH 啟動器與 ConPTY 實作。

使用範例見[專案根目錄的建置與執行說明](../README.md#建置與執行)。
