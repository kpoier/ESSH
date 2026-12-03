# 自動化測試

- `escape_input.cpp` 驗證登入前後的本地指令啟用、`~h`、`~p`、`~u` 和 `~d`、Win32 鍵盤事件、原生 SSH 指令轉送，以及帶有 bracketed paste 標記的輸入。
- `remote_directory.cpp` 驗證分段的 OSC 7、回覆位置、延後或分段的查詢回顯、一般輸出的保留、路徑解碼，以及按需查詢的提示行限制和逾時。

從專案根目錄建置後執行 `ctest --test-dir build -C Debug --output-on-failure`。

單檔傳輸可用本機 SSH/SFTP 測試主機驗收。以 SSH 別名登入、切換目錄、用 `~u` 上傳含空格的測試檔，再用 `~d` 下載到另一個本機檔名，比對內容。再測試拒絕覆寫、下載不存在的檔案，以及傳輸後在同一個遠端 Shell 執行一般指令。
