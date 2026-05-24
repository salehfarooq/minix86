#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <driver/timer.h>
#include <fs/hfs.h>
#include <fs/vfs.h>
#include <init/tty.h>

#define printf printk

#define SHELL_INPUT_SIZE 160
#define SHELL_MAX_ARGS   10
#define SHELL_TEXT_SIZE  256
#define SHELL_READ_SIZE  128

extern uint32_t kernel_start;
extern uint32_t kernel_end;

static int parse_args(char *input, char **argv, int max_args)
{
    int argc = 0;
    char *token = strtok(input, " ");
    while (token && argc < max_args)
    {
        argv[argc++] = token;
        token = strtok(NULL, " ");
    }
    return argc;
}

static void print_status(const char *action, int32_t status)
{
    if (status == 0)
    {
        printf("%s: ok\n", action);
    }
    else
    {
        printf("%s: failed (%d)\n", action, status);
    }
}

static const char *arg_or(char **argv, int argc, int index, const char *fallback)
{
    return (index < argc) ? argv[index] : fallback;
}

static void join_text_args(char **argv, int argc, int start, char *out, uint32_t out_size)
{
    uint32_t pos = 0;
    out[0] = '\0';

    for (int i = start; i < argc; i++)
    {
        if (i > start && pos + 1 < out_size)
        {
            out[pos++] = ' ';
        }

        const char *src = argv[i];
        while (*src && pos + 1 < out_size)
        {
            out[pos++] = *src++;
        }
    }

    out[pos] = '\0';
}

static void cmd_help(void)
{
    printf("Commands:\n");
    printf("  help, clear, echo <text>, kinfo, ticks\n");
    printf("  hfs_format [device]\n");
    printf("  mount [device] [path] [type]\n");
    printf("  mkdir <path>, touch <path>, write <path> <text>, cat <path>, rm <path>\n");
}

static void cmd_kinfo(void)
{
    uint32_t start = (uint32_t)(uintptr_t)&kernel_start;
    uint32_t end = (uint32_t)(uintptr_t)&kernel_end;
    printf("kernel_start=0x%x\n", start);
    printf("kernel_end=0x%x\n", end);
    printf("kernel_size=%u bytes\n", end - start);
}

static void cmd_hfs_format(int argc, char **argv)
{
    const char *device = arg_or(argv, argc, 1, "hd0");
    print_status("hfs_format", hfs_format(device));
}

static void cmd_mount(int argc, char **argv)
{
    const char *device = arg_or(argv, argc, 1, "hd0");
    const char *path = arg_or(argv, argc, 2, "/disk");
    const char *type = arg_or(argv, argc, 3, "hfs");

    if (vfs_get_mounted(path))
    {
        printf("mount: %s already mounted\n", path);
        return;
    }

    print_status("mount", vfs_mount(device, path, type));
}

static void cmd_touch(int argc, char **argv)
{
    if (argc < 2)
    {
        printf("usage: touch <path>\n");
        return;
    }

    print_status("touch", vfs_create(argv[1], 0));
}

static void cmd_mkdir(int argc, char **argv)
{
    if (argc < 2)
    {
        printf("usage: mkdir <path>\n");
        return;
    }

    print_status("mkdir", vfs_mkdir(argv[1]));
}

static void cmd_rm(int argc, char **argv)
{
    if (argc < 2)
    {
        printf("usage: rm <path>\n");
        return;
    }

    print_status("rm", vfs_remove(argv[1]));
}

static void cmd_write(int argc, char **argv)
{
    if (argc < 3)
    {
        printf("usage: write <path> <text>\n");
        return;
    }

    file_t *file = vfs_open(argv[1], 0);
    if (!file)
    {
        if (vfs_create(argv[1], 0) != 0)
        {
            printf("write: could not create %s\n", argv[1]);
            return;
        }
        file = vfs_open(argv[1], 0);
    }

    if (!file)
    {
        printf("write: could not open %s\n", argv[1]);
        return;
    }

    char text[SHELL_TEXT_SIZE];
    join_text_args(argv, argc, 2, text, sizeof(text));
    int32_t written = vfs_write(file, text, strlen(text));
    vfs_close(file);

    if (written >= 0)
    {
        printf("write: %d bytes\n", written);
    }
    else
    {
        printf("write: failed (%d)\n", written);
    }
}

static void cmd_cat(int argc, char **argv)
{
    if (argc < 2)
    {
        printf("usage: cat <path>\n");
        return;
    }

    file_t *file = vfs_open(argv[1], 0);
    if (!file)
    {
        printf("cat: could not open %s\n", argv[1]);
        return;
    }

    char buf[SHELL_READ_SIZE + 1];
    int32_t n = 0;
    do
    {
        n = vfs_read(file, buf, SHELL_READ_SIZE);
        if (n > 0)
        {
            buf[n] = '\0';
            printf("%s", buf);
        }
    } while (n > 0);

    vfs_close(file);
    printf("\n");
}

static void run_cmd(char *input)
{
    char *argv[SHELL_MAX_ARGS];
    int argc = parse_args(input, argv, SHELL_MAX_ARGS);
    if (argc == 0)
    {
        return;
    }

    if (strcmp(argv[0], "help") == 0)
    {
        cmd_help();
    }
    else if (strcmp(argv[0], "clear") == 0)
    {
        terminal_clear_scr();
    }
    else if (strcmp(argv[0], "echo") == 0)
    {
        for (int i = 1; i < argc; i++)
        {
            printf("%s%s", argv[i], (i + 1 < argc) ? " " : "");
        }
        printf("\n");
    }
    else if (strcmp(argv[0], "kinfo") == 0)
    {
        cmd_kinfo();
    }
    else if (strcmp(argv[0], "ticks") == 0)
    {
        printf("%u\n", get_system_tick_count());
    }
    else if (strcmp(argv[0], "hfs_format") == 0)
    {
        cmd_hfs_format(argc, argv);
    }
    else if (strcmp(argv[0], "mount") == 0)
    {
        cmd_mount(argc, argv);
    }
    else if (strcmp(argv[0], "mkdir") == 0)
    {
        cmd_mkdir(argc, argv);
    }
    else if (strcmp(argv[0], "touch") == 0)
    {
        cmd_touch(argc, argv);
    }
    else if (strcmp(argv[0], "write") == 0)
    {
        cmd_write(argc, argv);
    }
    else if (strcmp(argv[0], "cat") == 0)
    {
        cmd_cat(argc, argv);
    }
    else if (strcmp(argv[0], "rm") == 0)
    {
        cmd_rm(argc, argv);
    }
    else
    {
        printf("unknown command: %s\n", argv[0]);
    }
}

void shell(void)
{
    char line[SHELL_INPUT_SIZE];

    printf("\nMiniOS shell ready. Type help.\n");
    while (1)
    {
        printf("minios> ");
        line[0] = '\0';
        getlinek(line, sizeof(line));
        run_cmd(line);
    }
}
