# Lab5 用户程序

我们完成了 RISC-V uCore 用户系统调用、静态 ELF 装载、用户进程复制及退出回收。Ubuntu 虚拟机课程评分实测 130/130，双重 GDB 核对了 getpid 的 U → S → U 和返回值。

- [Markdown 实验报告](lab5-report.md)
- [南开模板 PDF](report-template/lab5-report.pdf)
- [LaTeX 报告源码](report-template/lab5-report.tex)

在 Ubuntu 的 Lab5 目录编译并执行默认用户程序 exit。

```bash
export PATH="$HOME/riscv-elf-toolchains/bin:$PATH"
make -j4
make qemu
```

QEMU 中按 Ctrl+A，松开后再按小写 x 退出。在 shell 执行 `make grade` 运行课程评分。评分会先清理本目录的编译产物。

选做写时复制使用独立编译配置。

```bash
make clean
make -j4 build-cowcheck DEFS=-DLAB5_COW
make qemu
```

预期看到 `cowcheck pass: write isolation, wait, and sole owner.` 以及 `init check memory pass.`。
