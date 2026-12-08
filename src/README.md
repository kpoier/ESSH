# 原始碼

- `main.cpp` 是 `essh` 的程式入口。`--version` 顯示 CMake 提供的 ESSH 版本，`--license` 顯示建置時從 `LICENSE` 嵌入的完整 MIT 授權。其他一般呼叫依參數選擇互動式終端機或直接啟動 OpenSSH，並回傳 OpenSSH 的結束碼。啟動器本身的錯誤會寫到標準錯誤串流。
- `ssh_mode.cpp` 和 `ssh_mode.hpp` 判斷 SSH 參數是否要求互動式 Shell，並擷取檔案傳輸用的主機與連線參數。OpenSSH 登入仍使用原始命令列。
- `escape_input.cpp` 和 `escape_input.hpp` 處理本地 Escape。`EscapeInput` 辨識 `~h`、`~p`、`~u`、`~d`、`~l`、`~c` 並轉送其餘 SSH 輸入。`LocalLineInput` 將 Win32 鍵盤事件和 VT 貼上序列解析為本地傳輸輸入。上傳的來源提示以 `Ctrl+O` 開啟選檔，並會取消多行貼上。下載的遠端路徑欄位以 Tab 觸發補全，結果插入目前游標位置。
- `remote_directory.cpp` 和 `remote_directory.hpp` 辨識空白 Bash 提示行、擷取 OSC 7 回覆並解碼絕對路徑。`DirectoryQuery` 記錄查詢進度與逾時狀態，`DirectoryEchoTail` 辨識回覆後才出現的查詢指令尾端，`display_remote_directory()` 轉義顯示用的控制字元。
- [`platform/`](platform/README.md) 放置 Windows OpenSSH 啟動器與 ConPTY 實作。

## 本機建置

使用 Windows 11、CMake 3.21 以上及 Visual Studio 2022。安裝 Visual Studio 的「使用 C++ 的桌面開發」工作負載，含 MSVC v143 和 Windows SDK。

在專案根目錄開啟 PowerShell 或 CMD，執行以下命令。

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
.\build\Release\essh.exe --version
```

建置 Debug 版時，把上述命令中的 `Release` 改成 `Debug`。登入及傳檔步驟見[快速入門](../README.md#開始使用)。
