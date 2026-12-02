# Windows 程序與終端機

- `process.cpp` 和 `process.hpp` 提供 OpenSSH 的直接啟動及 ConPTY 啟動。兩種方式都使用系統目錄中的 `OpenSSH\ssh.exe`、原始命令列，以及 `CreateProcessW`。直接啟動會繼承目前三個標準串流。[CreateProcessW 文件](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessw)
- `terminal.cpp` 和 `terminal.hpp` 提供 `run_interactive_ssh()`。它在三個標準串流都連到主控台時使用 ConPTY，分別轉送 Unicode 輸入和終端輸出，並同步本機視窗尺寸。輸入交由 `EscapeInput` 辨識本地指令。輸出從 `DirectoryReports` 取得本次工作階段的遠端目錄狀態，供 `~p` 顯示。結束時先停止讀取本機輸入，再讀完 ConPTY 的剩餘輸出並還原本機模式。[ConPTY 文件](https://learn.microsoft.com/en-us/windows/console/creating-a-pseudoconsole-session)
- `win32.hpp` 提供共用的 Win32 控制代碼自動釋放及錯誤回報。

互動啟動時，ESSH 會在同一個 ConPTY 內啟動短暫的輔助程序。它只查詢主控台模式，在 OpenSSH 切換到互動模式後結束，通知 ESSH 啟用本地指令。認證階段的按鍵仍交給 OpenSSH。[GetConsoleMode 文件](https://learn.microsoft.com/en-us/windows/console/getconsolemode)

在專案根目錄建置後，可執行 `.\build\Debug\essh.exe -V` 驗證啟動。用 `.\build\Debug\essh.exe -G homelab` 查看主機別名的解析結果，或用 `.\build\Debug\essh.exe homelab` 登入。
