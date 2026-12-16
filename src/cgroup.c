#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/inotify.h>
#include <sys/wait.h>

#include "cgroup.h"
#include "macros.h"

#define POPULATED_SIZE 11
#define ULONG_LEN 51

static const char *minidock_path = "/sys/fs/cgroup/minidocker";
static const char *minidock_stc = "/sys/fs/cgroup/minidocker/cgroup.subtree_control";
static const char *root_stc = "/sys/fs/cgroup/cgroup.subtree_control";
static char populated_string[POPULATED_SIZE + 1];
static char ulong_s[ULONG_LEN + 1];


static inline int _open_at(int root_fd, char *name, int flags, char *err_msg) {
    
    int fd = openat(root_fd,  name, flags);

    if (fd == -1) {
        errP(err_msg);
    }

    return fd;
}


static inline void _rmdir(runtime_t *run_conf) {

    int dir_len = strlen(run_conf->name) + strlen(minidock_path) + 1;
    char *dir_path = (char *)calloc(dir_len + 1, 1);

    if (dir_path == NULL) {
        errP("Can't allocate memory for directory path\n");
    }
    
    if (snprintf(dir_path, dir_len + 1, "%s%s%s", minidock_path, "/", run_conf->name) != dir_len) {
        die("Failed to write to directory path\n");
    }

    errno = 0;
    if (rmdir(dir_path) == -1 && errno != ENOENT) {
        errP("Can't remove leaf directory\n");
    }
    free(dir_path);
}

static int write_file(const char *content, const char *file_path, int dir_fd) {

    int fd = openat(dir_fd, file_path, O_WRONLY | O_CLOEXEC);
    
    if (fd == -1) {
        return -1;
    }

    if (write(fd, content, strlen(content)) != (ssize_t)strlen(content)) {
        close(fd);
        return -1;
    }

    close(fd);
    return 0;
}

static int write_ulong_file(unsigned long num, const char *filename, int dir_fd) {

    snprintf(ulong_s, ULONG_LEN, "%lu", num);
    return write_file(ulong_s, filename, dir_fd);
}


static int read_populated(runtime_t *run_conf) {
    int event_fd = _open_at(run_conf->leaf_fd, "cgroup.events", O_RDONLY, "Can't open cgroup event file descriptor\n");

    if (read(event_fd, populated_string, POPULATED_SIZE) != POPULATED_SIZE) {
        die("Can't read populated memory\n");
    }  

    close(event_fd);
    return populated_string[10] == '1';
}

static void _wait_pid(int child_pid, runtime_t *run_conf) {

    int status;
    errno = 0;
    pid_t rv = waitpid(child_pid, &status, 0);

    if (rv == -1) {
        perror("Wait pid return with an error\n");
        goto free_folder;
    }

    if (!WIFEXITED(status)) {
        perror("Child process didn't end normaly\n");
    }

free_folder:
    int inot_fd = inotify_init();

    if (inot_fd == -1) {
        errP("Couldn't initialise inotify fd\n");
    }

    int event_lens = strlen(minidock_path) + strlen(run_conf->name) + strlen("/cgroup.events") + 1;
    char *events_path = (char *)calloc(event_lens + 1, 1);

    if (events_path == NULL) {
        errP("We couldn't allocate memory for event path string\n");
    }

    if (snprintf(events_path, event_lens + 1, "%s%c%s%s", minidock_path, '/', run_conf->name, "/cgroup.events") != event_lens) {
        free(events_path);
        die("Can't write to a string that we need for cgroup.events path\n");
    }

    int inot_wd = inotify_add_watch(inot_fd, events_path, IN_MODIFY);

    if (inot_wd == -1) {
        free(events_path);
        errP("Couldn't add watch for cgroup.events file\n");
    }

    if (write_file("1", "cgroup.kill", run_conf->leaf_fd) == -1) {
        errP("Couldn't kill the cgroup \n");
    }

    int populated = read_populated(run_conf);
    char event_s[sizeof(struct inotify_event) + 1];

    while (populated) {
        rv = read(inot_fd, event_s, sizeof(struct inotify_event));

        if (rv == -1) {
            free(events_path);
            die("Read event failed\n");
        }

        populated = read_populated(run_conf);
    }
    
    free(events_path);
    inotify_rm_watch(inot_fd, inot_wd);
    close(inot_fd);
}

void setup_root(runtime_t *run_conf) {
    
    errno = 0;
    int rv = mkdir(minidock_path, 0755);

    if (rv == -1 && errno != EEXIST) {
        errP("Can't create the cgroup minidocker directory\n");
    }

    if(write_file("+cpu +memory +pids", root_stc, AT_FDCWD) == -1) {
        errP("Can't write to root subtree control");
    }

    if (write_file("+cpu +memory +pids", minidock_stc, AT_FDCWD) == -1) {
        errP("Can't write to minidock subtree control");
    }

    run_conf->root_fd = open(minidock_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);

    if (run_conf->root_fd == -1) {
        errP("Cant' open a root_fd directory\n");
    }
}



void setup_leaf(runtime_t *run_conf, bool first) {
    errno = 0;
    int rv =  mkdirat(run_conf->root_fd, run_conf->name, 0755);
    int exists = errno == EEXIST;

    if (rv == -1 && (!first || !exists)) {
        errP("Can't create leaf directory\n");
    }

    run_conf->leaf_fd = _open_at(run_conf->root_fd, run_conf->name, O_RDONLY | O_CLOEXEC | O_DIRECTORY, "Can't open leaf fd directory\n");

    if (exists) {
        int populated = read_populated(run_conf);

        if (populated) {
            die("There is a container with the same name running\n");
        } else {
            printf("There is a stale container with the same name\n");
            close(run_conf->leaf_fd);
            _rmdir(run_conf);
            setup_leaf(run_conf, false);
        }

    }
}

int write_limits(runtime_t *run_conf, cgroup_conf_t *cgroup_conf) {    

    if (write_ulong_file(lround(cgroup_conf->cpus * 100000LU), "cpu.max", run_conf->leaf_fd) == -1) { perror("cpu.max failed"); goto cleanup_label;} 
    if (write_ulong_file(cgroup_conf->cpu_weight, "cpu.weight", run_conf->leaf_fd) == -1) { perror("cpu.weight failed"); goto cleanup_label;}
    if (write_ulong_file(cgroup_conf->mem_max, "memory.max", run_conf->leaf_fd) == -1) {perror("memory.max failed"); goto cleanup_label;}
    if (write_ulong_file(cgroup_conf->mem_high, "memory.high", run_conf->leaf_fd) == -1) { perror("memory.high failed"); goto cleanup_label;}
    if (write_ulong_file(cgroup_conf->pid_max, "pids.max", run_conf->leaf_fd) == -1) {perror("pids.max failed\n"); goto cleanup_label;}
    return 0;

cleanup_label:
    cleanup(-1, run_conf);
    return -1;
}


void cleanup(int child_pid, runtime_t *run_conf) {
    if (child_pid != -1) {
        _wait_pid(child_pid, run_conf);
    }

    close(run_conf->leaf_fd);
    run_conf->leaf_fd = -1;
    _rmdir(run_conf);
}