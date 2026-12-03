# 自動化測試

- `escape_input.cpp` 驗證登入前後的本地指令啟用、跨讀取的 `~h` 與 `~p`、Win32 鍵盤事件、原生 SSH 指令轉送，以及帶有 bracketed paste 標記的輸入。
- `remote_directory.cpp` 驗證分段的 OSC 7、回覆位置、延後或分段的查詢回顯、一般輸出的保留、路徑解碼，以及按需查詢的提示行限制和逾時。

從專案根目錄建置後執行 `ctest --test-dir build -C Debug --output-on-failure`。
