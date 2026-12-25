#include <ulib.h>
#include <stdio.h>
#include <file.h>
#include <stat.h>
#include <string.h>
#include <unistd.h>

// 只改镜像中的专用测试文件。静态数组还能检查 ELF 的 BSS 清零。
static char out[9000], in[9001];
int main(int argc, char **argv) {
    assert(argc == 3 && !strcmp(argv[1], "alpha") && !strcmp(argv[2], "beta"));
    assert(!argv[argc]);
    int fd = open("/scratch", O_RDWR | O_TRUNC);
    assert(fd >= 0);
    for (int i = 0; i < sizeof(out); i++) {
        assert(!out[i]);
        out[i] = (i * 13 + 7) % 127;
    }
    assert(write(fd, out, 0) == 0);
    assert(write(fd, out, sizeof(out)) == sizeof(out));
    // 在块末前 3 字节开始覆盖，前后未覆盖的字节应保持不变。
    memset(out + 4093, 'Q', 4200);
    assert(seek(fd, 4093, LSEEK_SET) == 0);
    assert(write(fd, out + 4093, 4200) == 4200);
    struct stat st;
    assert(fstat(fd, &st) == 0 && st.st_size == sizeof(out));
    assert(seek(fd, 0, LSEEK_SET) == 0);
    assert(read(fd, in, sizeof(in)) == sizeof(out));
    assert(!memcmp(out, in, sizeof(out)) && read(fd, in, 1) == 0);
    assert(seek(fd, 4093, LSEEK_SET) == 0);
    int pid = fork();
    assert(pid >= 0);
    if (!pid) {
        assert(read(fd, in, 4200) == 4200 && !memcmp(in, out + 4093, 4200));
        close(fd);
        exit(37);
    }
    int status = 0;
    assert(waitpid(pid, &status) == 0 && status == 37);
    assert(read(fd, in, 1) == 1 && in[0] == 'Q');
    close(fd);
    cprintf("fscheck PASS: argv bss 9000 bytes cross-block EOF fork fd\n");
    return 0;
}
