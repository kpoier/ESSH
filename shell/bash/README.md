# Bash 按需查詢工作目錄

`essh.bash` 在建置時嵌入 `essh.exe`。使用者在提示行按 `~p` 時，ESSH 才把查詢送到現有的 Bash。查詢在暫時的子 Shell 中讀取 `$PWD`，再透過 OSC 7 回傳百分比編碼的路徑。登入階段使用 OpenSSH 原有的互動式 Shell 啟動流程。[OpenSSH 登入流程](https://man.openbsd.org/sshd#LOGIN_PROCESS)

在 Linux 啟用 SSH 和 SFTP，並以 Bash 的空白提示行操作即可。內嵌的查詢由 ESSH 送出，伺服器可沿用現有 Bash 設定。

在 Windows 的專案根目錄登入。將 `homelab` 換成你的 SSH 主機別名。

```powershell
.\build\Release\essh.exe homelab
```

登入後，在空白的遠端 Bash 提示行按 `~`、`p`，即可查看當下的路徑。支援 `使用者@主機:目錄$` 形式的 Bash 提示行。切換目錄後再按一次，就會查詢新的路徑。

ESSH 收到有效回覆時會略過查詢指令的回顯。若 Bash 提示行尚未出現，`~p` 會提示等待。查詢使用帶有前置空格的指令，歷史記錄沿用該 Bash 的設定。[Bash 歷史記錄設定](https://man7.org/linux/man-pages/man1/bash.1.html#HISTORY)
