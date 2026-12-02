# Bash 工作目錄回報

`essh.bash` 在 Bash 顯示主要提示行前，用 OSC 7 回報 `$PWD`。路徑以 file URI 傳送，空格和非 ASCII 位元組會經過百分比編碼。腳本會保留既有的 `PROMPT_COMMAND`，並避免重複載入時重複註冊。[Bash PROMPT_COMMAND 文件](https://man7.org/linux/man-pages/man1/bash.1.html#PROMPTING)

在 Windows 的專案根目錄，把腳本複製到遠端家目錄。將 `homelab` 換成你的 SSH 主機別名。

```powershell
scp .\shell\bash\essh.bash homelab:~/essh.bash
.\build\Debug\essh.exe homelab
```

登入後，在遠端 Bash 執行下列指令。

```bash
source ~/essh.bash
cd /tmp
```

提示行出現後，依序按 `~`、`p`，即可看到 `ESSH remote directory: /tmp`。報告範圍是目前 SSH 工作階段中的 Bash。

若要讓日後的互動式 Bash 自動回報，在遠端 `~/.bashrc` 的提示行設定之後加入 `source ~/essh.bash`。
