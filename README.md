# ESSH

ESSH v1.4.1 讓你在 Windows 的 SSH 工作階段上傳和下載檔案。

## 開始使用

確認 Windows 已啟用 OpenSSH 用戶端，遠端主機已啟用 SSH 和 SFTP。傳檔需使用可直接登入的 SSH 金鑰，例如已加入 SSH agent 的金鑰。

下載 `essh.exe`，在檔案所在的資料夾開啟 PowerShell 或 CMD。[GitHub Releases](https://github.com/kpoier/ESSH/releases)

```powershell
.\essh.exe user@host
```

把 `user@host` 換成你的帳號和主機位址，也可以用原本的 SSH 別名，例如 `home`。

## 上傳檔案

1. 在空白的遠端提示行按 `~u`。按 `Ctrl+O` 選檔，或輸入本機檔案路徑後按 Enter。
2. 直接按 Enter 上傳到遠端目前資料夾，或輸入遠端目的資料夾後按 Enter。

## 下載檔案

1. 在空白的遠端提示行按 `~d`，輸入遠端檔名或路徑後按 Enter。
2. 直接按 Enter 存到 Windows 的「下載」資料夾，或輸入本機目的路徑後按 Enter。

上傳與下載都會顯示來源和目的地。核對後輸入 `y` 並按 Enter 開始傳輸。

[從原始碼建置](https://github.com/kpoier/ESSH/blob/main/src/README.md#本機建置) · [MIT 授權](LICENSE)
