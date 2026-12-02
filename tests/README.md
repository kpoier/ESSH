# 自動化測試

`escape_input.cpp` 驗證本地 Escape 辨識、跨讀取的 `~h`、Win32 鍵盤事件、游標回報、輸入法組字事件、原生 SSH 指令轉送，以及帶有 bracketed paste 標記的輸入。測試直接餵入位元組，可在本機獨立執行。

從專案根目錄建置後執行 `ctest --test-dir build -C Debug --output-on-failure`。
