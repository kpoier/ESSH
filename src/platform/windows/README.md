# Windows 程序啟動

- `process.hpp` 宣告 `essh::platform::windows::run_system_ssh()`。呼叫時會使用 ESSH 收到的命令列參數，並在 OpenSSH 結束後回傳 32 位元結束碼。Win32 或啟動錯誤以例外回報，由程式入口處理。
- `process.cpp` 透過 `GetSystemDirectoryW` 找到系統目錄中的 `OpenSSH\ssh.exe`，再用 `CreateProcessW` 啟動它。子程序繼承目前的標準輸入、輸出和錯誤串流。參數沿用原始命令列，保留含空格的路徑和引號。[CreateProcessW 文件](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessw)

在專案根目錄建置後，可執行 `.\build\Debug\essh.exe -V` 驗證啟動。用 `.\build\Debug\essh.exe -G homelab` 查看主機別名的解析結果，或用 `.\build\Debug\essh.exe homelab` 登入。
