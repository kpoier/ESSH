# ESSH（Enhanced SSH）

ESSH 是 Windows 上的 SSH 命令列工具。專案採用方案 A，由 ESSH 啟動 Windows 內建的 OpenSSH，沿用現有的主機別名、設定、認證和登入畫面。目前版本為 `v0.5.3`，可在互動式 Bash 按需查看遠端工作目錄。

## 開發環境

- Windows 11、Git 和 PowerShell。
- Visual Studio 2022 或同版本的 Build Tools，安裝「使用 C++ 的桌面開發」工作負載、MSVC v143 和 Windows SDK。[Microsoft 安裝說明](https://learn.microsoft.com/zh-tw/cpp/build/vscpp-step-0-installation?view=msvc-170)
- CMake 3.21 以上，供 Visual Studio 2022 產生器使用。[CMake 產生器說明](https://cmake.org/cmake/help/latest/generator/Visual%20Studio%2017%202022.html)
- 執行時需要 Windows 內建的 OpenSSH 用戶端。若 ESSH 顯示 `Windows OpenSSH Client was not found`，可從 Windows 的「選用功能」安裝 OpenSSH 用戶端。[Windows OpenSSH 安裝說明](https://learn.microsoft.com/zh-tw/windows-server/administration/openssh/openssh_install_firstuse)

## 建置與執行

在專案根目錄用 PowerShell 或 CMD 建置 x64 Debug 版本，並確認能啟動 Windows OpenSSH。

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Debug
.\build\Debug\essh.exe -V
```

`-V` 顯示的是 Windows OpenSSH 的版本。建置輸出放在 `build/`，Git 會依照 `.gitignore` 排除它。

和使用 `ssh` 一樣，可傳入已設定的主機別名，或指定使用者、主機和連接埠。

```powershell
.\build\Debug\essh.exe homelab
.\build\Debug\essh.exe -p 2222 user@host
```

ESSH 將參數與標準輸入、輸出和錯誤串流交給 OpenSSH，並回傳它的結束碼。在 PowerShell 可用 `$LASTEXITCODE` 查看，在 CMD 則可用 `echo %ERRORLEVEL%`。

從 Windows Terminal 的 PowerShell 或 CMD 登入時，可在遠端 Bash 使用 Tab 補全、方向鍵、`Ctrl+C` 和 Vim。調整視窗大小時，ESSH 會同步遠端終端機的行列數。帶遠端指令的呼叫、`-T` 以及使用管線或重新導向的呼叫會直接交給 OpenSSH，保留個別的標準串流。

```powershell
.\build\Debug\essh.exe homelab "uname -s"
```

## 本地控制指令

從專案根目錄用 `.\build\Debug\essh.exe homelab` 開啟互動式連線。登入後，在第一個遠端提示行或一般指令結束後的行首，直接依序按 `~` 和 `h`。按下 `h` 時會立即顯示 `ESSH local commands`。看完說明後，可按 Enter 讓遠端 Shell 顯示新的提示行。

OpenSSH 使用預設 Escape 字元時，`~?` 顯示原生說明，`~.` 斷開連線，`~~` 傳送一個 `~`。一般指令中的 `~h` 與帶有 bracketed paste 標記的貼上文字照常轉送。[OpenSSH Escape 指令](https://man.openbsd.org/ssh#ESCAPE_CHARACTERS)

在空白的遠端 Bash 提示行依序按 `~`、`p`，即可查詢當下的工作目錄。ESSH 在收到查詢時才向同一個 Shell 送出一次性查詢，登入畫面由原生 SSH 處理。適用於單層 SSH 工作階段及 `使用者@主機:目錄$` 形式的 Bash 提示行。[Bash 按需查詢說明](shell/bash/README.md)

## 專案目錄

- `CMakeLists.txt` 定義 `essh` 執行檔及 C++20 編譯設定。
- [`src/`](src/README.md) 是 C++ 原始碼目錄，內有程式入口與模組說明。
- [`shell/`](shell/README.md) 包含遠端 Shell 整合腳本。
- [`tests/`](tests/README.md) 說明如何執行本地指令和遠端路徑的自動化測試。
- [版本開發計畫](ROADMAP.md) 列出各版本的功能目標與驗收條件。

新增原始碼目錄時，請在該目錄放一份 `README.md`，說明目錄職責、主要檔案和使用方式。模組隨功能開發逐步加入。

## 授權

本專案採用 MIT 授權，全文見 [LICENSE](LICENSE)。
