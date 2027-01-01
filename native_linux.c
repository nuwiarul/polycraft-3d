// Linux POSIX OS integration for PolyCraft 3D:
//  - Safe fork/execvp/pipe native dialogs via zenity (GNOME/GTK) with automatic kdialog (KDE) fallback
//  - Zero compile-time GTK/Qt dependency; works on both Wayland and X11

#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

static int32_t run_dialog_cmd(char *const argv[], uint8_t *out, size_t cap) {
    if (!out || cap == 0) return 0;
    int pfd[2];
    if (pipe(pfd) != 0) return 0;

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return 0;
    }
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[1]);
        FILE *devnull = fopen("/dev/null", "w");
        if (devnull) {
            dup2(fileno(devnull), STDERR_FILENO);
            fclose(devnull);
        }
        execvp(argv[0], argv);
        _exit(127);
    }

    close(pfd[1]);
    size_t total = 0;
    while (total < cap) {
        ssize_t rd = read(pfd[0], out + total, cap - total);
        if (rd <= 0) break;
        total += (size_t)rd;
    }
    close(pfd[0]);

    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) return 0;

    // Trim trailing newline/CR
    while (total > 0 && (out[total - 1] == '\n' || out[total - 1] == '\r')) {
        total--;
    }
    return (int32_t)total;
}

int32_t gv_install_drop_hook(void) {
    return 1;
}

int32_t gv_poll_dropped_file(uint8_t *out, size_t cap) {
    (void)out;
    (void)cap;
    return 0;
}

int32_t gv_open_file_dialog(uint8_t *out, size_t cap) {
    char *zen_args[] = {
        "zenity", "--file-selection",
        "--title=PolyCraft 3D — Open 3D Model",
        "--file-filter=3D Models (*.glb *.gltf *.fbx *.obj *.stl *.ply *.glb.gz) | *.glb *.gltf *.fbx *.obj *.stl *.ply *.glb.gz *.gltf.gz",
        "--file-filter=All Files | *",
        NULL
    };
    int32_t n = run_dialog_cmd(zen_args, out, cap);
    if (n > 0) return n;

    char *kd_args[] = {
        "kdialog", "--getopenfilename", ".",
        "*.glb *.gltf *.fbx *.obj *.stl *.ply *.glb.gz|3D Models",
        "--title", "PolyCraft 3D — Open 3D Model",
        NULL
    };
    return run_dialog_cmd(kd_args, out, cap);
}

int32_t gv_save_file_dialog(
    const uint8_t *default_name, size_t name_len,
    int32_t fmt_idx,
    uint8_t *out, size_t cap
) {
    (void)fmt_idx;
    char def_buf[1024];
    def_buf[0] = '\0';
    if (default_name && name_len > 0) {
        size_t cn = name_len < (sizeof(def_buf) - 1) ? name_len : (sizeof(def_buf) - 1);
        memcpy(def_buf, default_name, cn);
        def_buf[cn] = '\0';
    } else {
        strcpy(def_buf, "model.glb");
    }

    char fname_arg[1060];
    snprintf(fname_arg, sizeof(fname_arg), "--filename=%s", def_buf);

    char *zen_args[] = {
        "zenity", "--file-selection", "--save", "--confirm-overwrite",
        "--title=PolyCraft 3D — Export 3D Model",
        fname_arg,
        NULL
    };
    int32_t n = run_dialog_cmd(zen_args, out, cap);
    if (n > 0) return n;

    char *kd_args[] = {
        "kdialog", "--getsavefilename", def_buf,
        "--title", "PolyCraft 3D — Export 3D Model",
        NULL
    };
    return run_dialog_cmd(kd_args, out, cap);
}

int32_t gv_open_multi_files_dialog(uint8_t *out, size_t cap) {
    char *zen_args[] = {
        "zenity", "--file-selection", "--multiple", "--separator=\n",
        "--title=PolyCraft 3D — Select Files for Batch Convert",
        "--file-filter=3D Models (*.glb *.gltf *.fbx *.obj *.stl *.ply *.glb.gz) | *.glb *.gltf *.fbx *.obj *.stl *.ply *.glb.gz *.gltf.gz",
        "--file-filter=All Files | *",
        NULL
    };
    int32_t n = run_dialog_cmd(zen_args, out, cap);
    if (n > 0) return n;

    char *kd_args[] = {
        "kdialog", "--getopenfilename", "--multiple", "--separate-output", ".",
        "*.glb *.gltf *.fbx *.obj *.stl *.ply *.glb.gz|3D Models",
        "--title", "PolyCraft 3D — Select Files for Batch Convert",
        NULL
    };
    return run_dialog_cmd(kd_args, out, cap);
}

int32_t gv_pick_folder_dialog(uint8_t *out, size_t cap) {
    char *zen_args[] = {
        "zenity", "--file-selection", "--directory",
        "--title=PolyCraft 3D — Select Output Folder",
        NULL
    };
    int32_t n = run_dialog_cmd(zen_args, out, cap);
    if (n > 0) return n;

    char *kd_args[] = {
        "kdialog", "--getexistingdirectory", ".",
        "--title", "PolyCraft 3D — Select Output Folder",
        NULL
    };
    return run_dialog_cmd(kd_args, out, cap);
}
