[English](README.md) | [العربية](README.ar.md) | **中文** | [Español](README.es.md) | [Français](README.fr.md) | [Русский](README.ru.md)

# Archimedes

[![License](https://img.shields.io/badge/license-GPL--2.0--or--later-blue.svg)](COPYING)
[![GTK](https://img.shields.io/badge/GTK-4.12%2B-lightgrey.svg)](#构建)
[![libadwaita](https://img.shields.io/badge/libadwaita-1.5%2B-lightgrey.svg)](#构建)
[![Build](https://img.shields.io/badge/build-Meson%20%7C%20CMake%20%E2%89%A5%203.21-brightgreen.svg)](README_BUILD.md)

Archimedes 是 **GNOME-PLUS** 软件套件中的归档管理器，用 C 编写，
界面基于 **GTK 4** / **libadwaita**，后端使用 **libarchive**。
应用 ID：`org.gnome.Archimedes`。

Archimedes 是 [**GNOME File Roller**](https://gitlab.gnome.org/GNOME/file-roller)（作者 Paolo Bacchilega 及
GNOME 贡献者）的分支——衍生作品，针对现代 GTK 4 / libadwaita 技术栈重新打造，
采用直接的 `libarchive` 后端和多线程优化（见[来源与致谢](#来源与致谢)）。

![Archimedes 主窗口 — 浅色与深色主题](docs/screenshot.png)

## 界面

- **标题栏**：后退/前进导航按钮、**打开**、搜索、路径栏（`Ctrl+L`）
  及文件夹菜单按钮、**添加文件**，以及主（汉堡）菜单。主菜单包含：
  新建 / 打开 / 另存为 / 添加文件；解压 / 删除 / 测试 / 属性；
  排序方式 ▸；首选项 / 快捷键 / 帮助 / 关于 / 退出。
- **文件表格**：名称 / 大小 / 类型 / 修改时间列，带图标和类型说明；
  点击列标题（或从菜单）排序，列可用鼠标重新排列和调整宽度。
- **“..”条目**：子文件夹中第一行，用于返回上一级（WinRAR 风格；
  归档根目录没有此条目，因为无处可上）。
- **归档注释**：当归档带有注释时，显示在文件列表上方的区域中。
- **右键上下文菜单**：打开、解压…、复制、剪切、重命名…、删除。
- **起始屏幕**：未打开归档时显示最近使用的归档列表。

## 功能

- **浏览归档**：文件夹导航、路径栏、搜索、按名称/大小/类型/日期排序、
  最近归档列表。子文件夹中第一行始终是用于返回上一级的“..”条目。
- **创建与写入**：ZIP、7z、TAR、TAR.GZ、TAR.XZ、TAR.BZ2、TAR.ZST、TAR.LZ4。
- **读取**：RAR、ISO、CAB、DEB 以及 libarchive 支持的其他格式。
- **提取**全部文件或仅选中的文件，保留文件夹结构，可选择覆盖策略。
- **编辑归档**：添加、删除和重命名条目，可撤销上一次删除。
- **归档注释**：读取 ZIP 归档注释（EOCD 记录）；仅当注释非空时
  显示在文件列表上方。
- **加密**：ZIP 使用 AES-256；提取和测试加密归档时提示输入密码。7z 和 tar
  不加密创建（libarchive 的 7z 写入器不支持加密），因此不为它们提供密码选项，后端也会拒绝密码。
- **完整性测试**（`测试`）和归档**属性**对话框。
- **双向拖放**：可将文件拖入应用窗口，也可从归档拖到文件管理器
  （如 Nautilus）：文件会解压到临时文件夹，并以标准 URI 列表传递。
- **本地化**：默认英语（源字符串）；提供联合国全部官方语言的翻译——
  阿拉伯语、简体中文、西班牙语、俄语和法语（`po/*.po`），复数形式
  遵循各语言规则。语言由系统区域设置决定。

## 构建

已在 Debian 13（trixie：GTK 4.18、libadwaita 1.7）和 Debian sid
（GTK 4.24、libadwaita 1.10）上验证。

### 依赖

要求：GTK ≥ 4.12、libadwaita ≥ 1.5、GLib ≥ 2.76、libarchive ≥ 3.6，
以及 Ninja、gettext，再加上 Meson 或 CMake ≥ 3.21（两种构建系统均受支持，
结果相同）。

**Debian / Ubuntu**

```sh
sudo apt install meson cmake ninja-build gettext \
    libgtk-4-dev libadwaita-1-dev libarchive-dev libglib2.0-dev
```

**Fedora**

```sh
sudo dnf install meson cmake ninja-build gettext \
    gtk4-devel libadwaita-devel libarchive-devel glib2-devel
```

**Arch Linux**

```sh
sudo pacman -S meson cmake ninja gettext gtk4 libadwaita libarchive glib2
```

### 使用 CMake 快速构建（推荐）

CMake 构建会自动为本机选择合适的预设（在 x86-64 上根据 CPU 检测
`x86-64-v3`/`x86-64-v4` 指令级别），以 release 模式启用 LTO 构建，并打印配置摘要：

```sh
git clone --depth 1 --branch main --no-tags https://github.com/AINOnoko/GNOME-Plus-Archimedes.git
cd GNOME-Plus-Archimedes

scripts/build.sh --test              # build/<arch>-release/ + ctest
scripts/install.sh                   # 安装到 ~/.local（无需 sudo）
sudo scripts/install.sh --system     # … 或安装到 /usr/local
```

常用变体：`scripts/build.sh --profile debug --sanitizers --test`、
`scripts/build.sh --arch x86-64`（可移植二进制）、`scripts/build.sh --native`、
`scripts/install.sh --uninstall`。也可以直接使用 CMake 预设：

```sh
cmake --preset x86-64-release && cmake --build --preset x86-64-release
ctest --preset x86-64-release
cmake --install build/x86-64-release --prefix ~/.local
```

提供 x86（32 位）、x86-64、x86-64-v3、x86-64-v4、ARMv7、AArch64、RISC-V 64
和 Elbrus（e2k，lcc/GNU）的预设，并附带交叉编译用的 toolchain 文件。
全部选项、配置文件和示例见 [README_BUILD.md](README_BUILD.md)。

### 使用 Meson 构建

```sh
meson setup build
meson compile -C build
meson test -C build        # 后端往返无头测试
sudo meson install -C build
```

在不使用 `sudo` 的情况下安装到主目录：

```sh
meson setup --prefix="$HOME/.local" build
meson compile -C build
meson install -C build
```

### 运行

```sh
archimedes                 # 显示最近归档的起始屏幕
archimedes archive.zip     # 打开指定归档
```

该应用也会出现在应用程序菜单中（文件 `org.gnome.Archimedes.desktop`），
并支持 “New Archive” 操作。

## 项目结构

```
src/        C 源代码（窗口、操作、对话框、libarchive 后端）
data/       GSettings 模式、.desktop、元信息、图标
po/         gettext 翻译：ar、es、fr、ru、zh_CN
tests/      后端往返无头测试
docs/       README 截图
cmake/      CMake 模块（架构标志、优化配置、GNOME 辅助函数、toolchain 文件）
scripts/    build.sh / install.sh —— 一条命令完成 CMake 构建与安装
```

构建入口：`meson.build`（Meson）以及 `CMakeLists.txt` +
`CMakePresets.json`（CMake，见 [README_BUILD.md](README_BUILD.md)）。

## 来源与致谢

Archimedes 基于 GNOME 桌面的归档管理器 [GNOME File Roller](https://gitlab.gnome.org/GNOME/file-roller)，其原作者为
**Paolo Bacchilega**，由 GNOME 贡献者维护。窗口、归档和对话框模块保留了
File Roller 的结构与命名（`fr-window`、`fr-archive`、`fr-application`、
`FileData` → `FrArchiveFile`、`dlg-*` → `fr-dialogs`），并针对 GTK 4 /
libadwaita 重新实现；File Roller 的辅助进程被直接的 `libarchive` 后端取代，
并加入并行解压、多线程 `.xz` 解码器和 ZIP 就地编辑。`src/` 中的每个文件都带有
SPDX 标识符、原始版权声明（如在 File Roller 中有对应文件）以及符合 GPL-2.0
§2(a) 的修改说明。参见 [AUTHORS](AUTHORS)。

## 许可证

GPL-2.0-or-later（GNU 通用公共许可证第 2 版，或您选择的任何更高版本）。
完整文本见 [COPYING](COPYING) 和 [LICENSE](LICENSE) 文件。

* Copyright © 2001–2024 Free Software Foundation, Inc. — GNOME File Roller，
  Paolo Bacchilega 及 GNOME 贡献者
* Copyright © 2025–2026 The GNOME-PLUS Project — Archimedes 贡献者
