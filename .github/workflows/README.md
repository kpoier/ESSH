# GitHub Actions

`release.yml` 在每次推送 `main` 時以 Visual Studio 2022 建置 Windows x64 Release，並執行 CTest。測試成功後，工作流程讀取 `essh.exe --version`，同時上傳經測試的單檔執行檔與含 README、MIT 授權的 ZIP。單檔使用靜態 MSVC 執行階段，執行時由 Windows OpenSSH 提供連線。

要發佈新版本，更新 `CMakeLists.txt` 的 `project(ESSH VERSION …)` 和 README 的版本，提交後推送 `main`。該版本第一次成功執行時，工作流程會為觸發的提交建立 `v<版本>` 標籤，並將 `essh.exe` 和 ZIP 附到 GitHub Release。後續推送沿用同一版號時，已發佈的 Release 保留原有標籤及檔案。

建置只需讀取倉庫，發佈使用工作流程內建的 `GITHUB_TOKEN`。若同版已有 Release 草稿，先到 GitHub Releases 核對草稿和附件，再決定完成該草稿或清除失敗的草稿後重跑。若已有標籤，工作流程會比對它和觸發這次建置的提交。
