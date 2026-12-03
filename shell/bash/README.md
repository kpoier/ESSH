# Bash 按需查詢工作目錄

`essh.bash` 在建置時嵌入 `essh.exe`，互動登入時透過 SSH 交給 Bash，由 `--rcfile` 從管道載入。它會讀取 Bash 登入啟動檔，配合現有的 `PROMPT_COMMAND` 建立這次連線的提示行狀態，並以 Readline 按鍵綁定回應目錄查詢。[Bash 啟動與 Readline 文件](https://man7.org/linux/man-pages/man1/bash.1.html)

在 Windows 的專案根目錄登入。將 `homelab` 換成你的 SSH 主機別名。

```powershell
.\build\Debug\essh.exe homelab
```

登入後，在空白的遠端 Bash 提示行按 `~`、`p`，即可查看當下的路徑。切換目錄後再按一次，就會查詢新的路徑。

平常 Bash 只通知 ESSH 何時正在等待輸入。按 `~p` 後，ESSH 會送出專用按鍵，Bash 才以 OSC 7 回傳經過百分比編碼的 `$PWD`。在 Bash 執行前景程式的期間，`~p` 會提示等待 Bash 提示行。伺服器端只需可透過 SSH 啟動互動式 Bash，初始化會隨工作階段結束。
