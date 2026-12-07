# ESSH（Enhanced SSH）

ESSH 是 Windows 上的 SSH 命令列工具，透過 Windows 內建的 OpenSSH 沿用現有的主機別名、設定、認證和登入畫面。目前版本為 `v1.4.1`，可查看遠端工作目錄、上傳單一檔案，以及下載檔案或整個資料夾。

## 開發環境

- Windows 11、Git 和 PowerShell。
- Visual Studio 2022 或同版本的 Build Tools，安裝「使用 C++ 的桌面開發」工作負載、MSVC v143 和 Windows SDK。[Microsoft 安裝說明](https://learn.microsoft.com/zh-tw/cpp/build/vscpp-step-0-installation?view=msvc-170)
- CMake 3.21 以上，供 Visual Studio 2022 產生器使用。[CMake 產生器說明](https://cmake.org/cmake/help/latest/generator/Visual%20Studio%2017%202022.html)
- 執行時需要 Windows 內建的 OpenSSH 用戶端。若 ESSH 顯示 `Windows OpenSSH Client was not found`，可從 Windows 的「選用功能」安裝 OpenSSH 用戶端。[Windows OpenSSH 安裝說明](https://learn.microsoft.com/zh-tw/windows-server/administration/openssh/openssh_install_firstuse)

## 建置與執行

在專案根目錄用 PowerShell 或 CMD 建置 x64 Release 版，再執行測試及查看版本。

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
.\build\Release\essh.exe --version
.\build\Release\essh.exe -V
```

`--version` 顯示 ESSH 的版本，`-V` 顯示 Windows OpenSSH 的版本。開發時可將上述命令中的 `Release` 改成 `Debug`。Git 會排除 `build/` 內的建置產物。

Windows x64 發佈檔案包含可直接執行的 `essh.exe` 及 ZIP。使用單檔時，請先啟用 Windows 的 OpenSSH 用戶端。`essh.exe --license` 可查看完整 MIT 授權。[GitHub Releases](https://github.com/kpoier/ESSH/releases) · [發佈工作流程](.github/workflows/README.md)

和使用 `ssh` 一樣，可傳入已設定的主機別名，或指定使用者、主機和連接埠。

```powershell
.\build\Release\essh.exe homelab
.\build\Release\essh.exe -p 2222 user@host
```

ESSH 將參數與標準輸入、輸出和錯誤串流交給 OpenSSH，並回傳它的結束碼。在 PowerShell 可用 `$LASTEXITCODE` 查看，在 CMD 則可用 `echo %ERRORLEVEL%`。

從 Windows Terminal 的 PowerShell 或 CMD 登入時，可在遠端 Bash 使用 Tab 補全、方向鍵、`Ctrl+C` 和 Vim。調整視窗大小時，ESSH 會同步遠端終端機的行列數。帶遠端指令的呼叫、`-T` 以及使用管線或重新導向的呼叫會直接交給 OpenSSH，保留個別的標準串流。

```powershell
.\build\Release\essh.exe homelab "uname -s"
```

## 本地控制指令

從專案根目錄用 `.\build\Release\essh.exe homelab` 開啟互動式連線。登入後，在第一個遠端提示行或一般指令結束後的行首，直接依序按 `~` 和 `h`。按下 `h` 時會立即顯示 `ESSH local commands`。辨識到空白的 Bash 提示行時，ESSH 會在說明下方重顯該提示行，可直接繼續輸入指令。

OpenSSH 使用預設 Escape 字元時，`~?` 顯示原生說明，`~.` 斷開連線，`~~` 傳送一個 `~`。一般指令中的 `~h` 與帶有 bracketed paste 標記的貼上文字照常轉送。[OpenSSH Escape 指令](https://man.openbsd.org/ssh#ESCAPE_CHARACTERS)

在空白的遠端 Bash 提示行依序按 `~`、`p`，即可查詢當下的工作目錄。ESSH 在收到查詢時才向同一個 Shell 送出一次性查詢，登入畫面由原生 SSH 處理。適用於單層 SSH 工作階段及 `使用者@主機:目錄$` 形式的 Bash 提示行。[Bash 按需查詢說明](shell/bash/README.md)

按 `~l` 可在檔案總管開啟 Windows 為目前使用者設定的「下載」資料夾。開啟的資料夾也是 `~d` 本機目的地留空時使用的路徑。

按 `~c` 可在同一個終端機開啟 Windows 命令提示字元。看到 `[ESSH local]` 時，輸入的指令會在本機執行。起始目錄是啟動 ESSH 時的 Windows 工作目錄。輸入 `exit` 可回到原 SSH 工作階段。

## 上傳與下載

- 在空白的遠端提示行按 `~u`。輸入 Windows 檔案路徑後按 Enter，或按 `Ctrl+O` 開啟 Windows 視窗選擇一個檔案。接著按 Enter 使用遠端目前目錄，或輸入遠端目的資料夾。上傳保留原檔名，遠端同名檔案可能覆寫。
- 在空白的遠端提示行按 `~d`。輸入遠端檔名或路徑後，可指定現有的 Windows 資料夾以沿用遠端檔名，也可輸入完整的目的檔案路徑以另存新檔。留空按 Enter 會下載到 Windows 為目前使用者設定的「下載」資料夾。ESSH 會標示同名檔案，傳輸成功後才覆寫。
- 輸入路徑時可直接使用空格。確認畫面會顯示來源和目的地，輸入 `y` 並按 Enter 才開始傳輸。傳輸完成、取消或失敗後，可繼續原本的 SSH 工作階段。

按下 `~u` 或 `~d` 後，可以立刻輸入或貼上路徑，再按 Enter。在本地傳輸提示按 `Ctrl+C`，或在選檔視窗按「取消」，即可回到原 SSH 工作階段。

在 `~d` 的遠端路徑欄位，輸入名稱開頭後按 Tab。唯一候選會直接補全，資料夾名稱後會加上 `/`，接著可按 Tab 補全下一層。多個候選會先補上共同前綴，再按 Tab 可列出候選並繼續編輯。補全區分大小寫，輸入 `.` 開頭可查找隱藏項目。清單包含一般檔案和資料夾。

相對路徑以目前的 Bash 目錄為準，例如 `temp/rep`。以 `/` 開頭的路徑可直接查詢 SFTP，例如 `/var/log/sys`。SFTP 查詢失敗時可繼續編輯或手動輸入完整路徑，查詢期間也可按 `Ctrl+C` 回到原 SSH 工作階段。補全後按 Enter 進入下載確認流程。

上傳和下載時，終端機會更新完成百分比、已傳輸量、速度和預估剩餘時間。下載中按 `Ctrl+C` 可取消，暫存檔會清除，既有目的檔仍可使用。再次下載會從頭開始。

在 `~d` 的遠端路徑提示可輸入資料夾或含 `*` 的檔名。批次下載使用一個現有的本機目的資料夾。

| 遠端輸入 | 下載結果 |
| --- | --- |
| `temp/` | 保留 `temp` 資料夾，遞迴下載其中的檔案和資料夾，包含隱藏項目。 |
| `temp/*` | 將 `temp` 下的非隱藏項目直接放進目的資料夾。符合的子資料夾會完整下載。 |
| `*` 或 `*.iso` | 在目前的遠端目錄比對非隱藏項目。 |

確認前會列出來源、目的地和將覆寫的檔案。遠端符號連結與特殊檔案會標示為略過，包括直接輸入 `link/` 或 `link/*` 的情況。批次中按 `Ctrl+C` 會停止剩餘傳輸並清除未完成的暫存檔，已下載的檔案會保留。

在 Windows Terminal 開啟 `~u` 後，可從檔案總管拖入一個檔案。檢查顯示的 Windows 路徑後按 Enter，再選遠端目錄並確認。[拖曳實機驗收進度](ROADMAP.md#v070-檔案選擇與拖曳上傳)

只有解析相對遠端路徑時才查詢 Bash。若讀不到目前目錄，請在提示中輸入以 `/` 開頭的遠端絕對路徑。絕對路徑可直接使用 SSH 與 SFTP，伺服器只需啟用這兩項服務。

傳輸使用 Windows 的 `scp.exe`，透過 SFTP 建立獨立連線。支援 SSH 別名、`[user@]host`、`-F`、`-i`、`-J`、`-p` 等連線參數。傳輸期間 ESSH 接管鍵盤，結束後將輸入交回 SSH 工作階段。傳輸連線使用非互動認證，例如已載入 SSH agent 的金鑰。若需要重新輸入密碼或金鑰密語，ESSH 會顯示傳輸失敗。[OpenSSH SCP 說明](https://man.openbsd.org/scp)

## 常見狀況

| 終端機顯示 | 處理方式 |
| --- | --- |
| `wait for the Bash prompt` | 等待前景指令結束，回到空白的 Bash 提示行，再按 `~p`。自訂提示行讀不到目錄時，傳輸可直接輸入遠端絕對路徑。 |
| `Permission denied (publickey)` | 傳輸連線需要可用於非互動認證的金鑰。請檢查主機別名、OpenSSH 的 `IdentityFile` 或 SSH agent。 |
| `No such file or directory` | 核對來源名稱、目前的遠端目錄，以及目的資料夾是否已存在。檔名區分大小寫時，請照原名稱輸入。 |
| `Connection closed` 或傳輸中斷 | 檢查 SSH 和 SFTP 連線。下載會保留既有目的檔，重試上傳前請先核對遠端檔案。 |

## 專案目錄

- `CMakeLists.txt` 定義 `essh` 執行檔及 C++20 編譯設定。
- [`src/`](src/README.md) 是 C++ 原始碼目錄，內有程式入口與模組說明。
- [`shell/`](shell/README.md) 包含遠端 Shell 整合腳本。
- [`tests/`](tests/README.md) 說明如何執行本地指令和遠端路徑的自動化測試。
- [版本開發計畫](ROADMAP.md) 列出各版本的功能目標與驗收條件。

新增原始碼目錄時，請在該目錄放一份 `README.md`，說明目錄職責、主要檔案和使用方式。模組隨功能開發逐步加入。

## 授權

本專案採用 MIT 授權，全文見 [LICENSE](LICENSE)。
