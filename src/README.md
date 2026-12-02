# 原始碼

`main.cpp` 是 `essh` 的程式入口。它呼叫 Windows 程序啟動模組，等待 OpenSSH 結束，然後回傳結束碼。啟動器本身的錯誤會寫到標準錯誤串流。

- [`platform/`](platform/README.md) 放置平台專用的系統操作，包括 Windows OpenSSH 啟動器。

使用範例見[專案根目錄的建置與執行說明](../README.md#建置與執行)。
