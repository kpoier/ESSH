# Windows 程序與終端機

- `process.cpp` 和 `process.hpp` 透過 `CreateProcessW` 啟動系統目錄中的 `OpenSSH\ssh.exe`。直接啟動使用原始命令列和三個標準串流。互動式 ConPTY 啟動沿用使用者的 SSH 參數，附加一次性的 Bash 初始化。[CreateProcessW 文件](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessw)
- `terminal.cpp` 和 `terminal.hpp` 提供 `run_interactive_ssh()`。它使用 ConPTY 轉送 Unicode 輸入和終端輸出，並同步視窗尺寸。輸入交由 `EscapeInput` 辨識 `~p`，在 Bash 提示行可用時送出查詢。輸出透過 `DirectoryReports` 核對工作階段識別值，再將結果交給目前等待的查詢。結束時停止讀取、讀完剩餘輸出並還原本機模式。[ConPTY 文件](https://learn.microsoft.com/en-us/windows/console/creating-a-pseudoconsole-session)
- `win32.hpp` 提供共用的 Win32 控制代碼自動釋放及錯誤回報。

互動啟動時，ESSH 會在同一個 ConPTY 內啟動短暫的輔助程序。它只查詢主控台模式，在 OpenSSH 切換到互動模式後結束，通知 ESSH 啟用本地指令。認證階段的按鍵仍交給 OpenSSH。[GetConsoleMode 文件](https://learn.microsoft.com/en-us/windows/console/getconsolemode)

在專案根目錄建置後，可執行 `.\build\Debug\essh.exe -V` 驗證啟動。用 `.\build\Debug\essh.exe -G homelab` 查看主機別名的解析結果，或用 `.\build\Debug\essh.exe homelab` 登入。
