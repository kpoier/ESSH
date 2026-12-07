# Windows 程序與終端機

- `process.cpp` 和 `process.hpp` 透過 `CreateProcessW` 啟動系統目錄中的 `OpenSSH\ssh.exe`。直接啟動使用原始命令列和三個標準串流。互動式 ConPTY 啟動也使用原始命令列，沿用 OpenSSH 的登入流程。[CreateProcessW 文件](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessw)
- `terminal.cpp` 和 `terminal.hpp` 提供 `run_interactive_ssh()`。它使用 ConPTY 轉送 Unicode 輸入和終端輸出，並同步視窗尺寸。收到 `~p` 時，ESSH 依主控台上已呈現的 Bash 提示行判斷是否可送出查詢。輸出按 OSC 7 回覆的位置切開，對應的回顯會在成功時略過。終端機結束時讀完剩餘輸出，再還原本機模式。[ConPTY 文件](https://learn.microsoft.com/en-us/windows/console/creating-a-pseudoconsole-session)
- `transfer.cpp` 和 `transfer.hpp` 處理 `~u` 與 `~d` 的遠端路徑查詢及傳輸確認，本地提示接續讀取 `terminal.cpp` 已讀入的主控台資料。上傳可讀取含引號及尾端空白的單檔路徑，並在確認前檢查來源是否為一般檔案。下載先寫入目的資料夾內的暫存檔，成功後才移到使用者確認的路徑。
- `file_picker.cpp` 和 `file_picker.hpp` 在 `~u` 的來源提示收到 `Ctrl+O` 時，以 Windows `IFileOpenDialog` 選取單一檔案。選取的路徑交回上傳流程。SSH 工作階段停止時，以視窗訊息喚醒原生對話框的執行緒，讓該執行緒關閉對話框。[Microsoft 選檔視窗介面](https://learn.microsoft.com/en-us/windows/win32/api/shobjidl_core/nn-shobjidl_core-ifileopendialog)
- `known_folders.cpp` 和 `known_folders.hpp` 讀取 Windows 為目前使用者設定的「下載」資料夾，供下載目的地留空時使用。`~l` 用同一路徑開啟檔案總管。[Microsoft Known Folder 說明](https://learn.microsoft.com/en-us/windows/win32/api/shlobj_core/nf-shlobj_core-shgetknownfolderpath)
- `sftp_directory.cpp` 和 `sftp_directory.hpp` 透過 Windows OpenSSH 的 SFTP 子系統讀取目錄，區分一般檔案、資料夾和特殊項目。批次下載共用一條目錄查詢連線，並以現有 SCP 流程逐檔暫存和存檔。下載路徑的 Tab 補全也使用此目錄介面。[SFTP v3 協議](https://datatracker.ietf.org/doc/html/draft-ietf-secsh-filexfer-02)
- `transfer.cpp` 的批次下載在讀取起始目錄前，透過 `SftpDirectory::entry_type()` 使用 `LSTAT` 逐段檢查路徑，遇到符號連結就略過。萬用字元以 SFTP 回傳的檔名字節比對，只解碼符合的檔名，接著檢查能否用原名存到 Windows。[SFTP 屬性查詢](https://datatracker.ietf.org/doc/html/draft-ietf-secsh-filexfer-02#section-6.8)
- `process.cpp` 的 `run_system_scp()` 以非互動模式執行系統的 `scp.exe`，透過 SFTP 傳輸。上傳與下載皆將 SCP 的進度輸出接到本機主控台，錯誤訊息仍由 ESSH 擷取。`terminal.cpp` 偵測下載期間的 `Ctrl+C`，由 `run_system_scp()` 停止傳輸程序。
- `process.cpp` 的 `run_local_command_prompt()` 在 `~c` 時把本機主控台交給 Windows `cmd.exe`，並在離開後還原主控台模式。SSH 斷線時會關閉該次命令提示字元。
- `win32.hpp` 提供共用的 Win32 控制代碼、COM 初始化、主控台模式還原及錯誤回報。

互動啟動時，ESSH 會在同一個 ConPTY 內啟動短暫的輔助程序。它只查詢主控台模式，在 OpenSSH 切換到互動模式後結束，通知 ESSH 啟用本地指令。認證階段的按鍵仍交給 OpenSSH。[GetConsoleMode 文件](https://learn.microsoft.com/en-us/windows/console/getconsolemode)

`~h` 顯示本地說明。若游標停在已辨識的空白 Bash 提示行，ESSH 會複製該行的字元和主控台色彩到說明下方，游標接續停在提示字元後。[ReadConsoleOutput 文件](https://learn.microsoft.com/en-us/windows/console/readconsoleoutput)

在專案根目錄建置後，可執行 `.\build\Debug\essh.exe -V` 驗證啟動。用 `.\build\Debug\essh.exe -G homelab` 查看主機別名的解析結果，或用 `.\build\Debug\essh.exe homelab` 登入。

本機傳輸提示在下一行清空回覆列。本機命令模式和傳輸期間，終端機暫存一般遠端輸出，結束時依序重播，並視需要恢復 Bash 提示。緩衝上限為 256 KiB，超出時會清出緩衝並恢復即時顯示。

解析相對遠端路徑之前，ESSH 可在兩個輸入欄位之間重播尚未顯示的 SSH 輸出並等待新的 Bash 提示，讓 `cd` 後的查詢取得新目錄。查詢逾時會隱藏該次輸入回顯，提示使用遠端絕對路徑。

`transfer.cpp` 的 `DownloadCompletion` 在按下 Tab 時才查詢 SFTP，於該次遠端路徑輸入期間重用連線、最近讀取的目錄清單，以及已查得的 Bash 工作目錄。`terminal.cpp` 保留查詢期間排隊的按鍵，收到 `Ctrl+C` 時結束該次下載流程。
