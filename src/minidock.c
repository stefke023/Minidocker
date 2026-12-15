
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <sched.h>
#include <sys/utsname.h>
#include <unistd.h>
#include <signal.h>
#include <wait.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <errno.h>
#include <sys/syscall.h>
#include <fcntl.h>
#include <stdbool.h>
#include <math.h>

#include "macros.h"
#include "conf_parse.h"
 
#define STACK_SIZE (1024 * 1024)
#define POPULATED_SIZE 11
#define ULONG_LEN 51

static const char *minidock_path = "/sys/fs/cgroup/minidocker";
static const char *minidock_stc = "/sys/fs/cgroup/minidocker/cgroup.subtree_control";
static const char *root_stc = "/sys/fs/cgroup/cgroup.subtree_control";
static char uts_stack[STACK_SIZE];
static char populated_string[POPULATED_SIZE + 1];
static char ulong_s[ULONG_LEN + 1];

void usage(void) {
    printf("You didn't call program as you should\n");
    printf("sudo ./build/program.out <hostname> <rootfs_path> <command> [args...]\n");
}

int pivot_root(const char *rootfs, const char *tmp_rootfs) {
    if (syscall(SYS_pivot_root, rootfs, tmp_rootfs) == -1)
        return -1;

    return chdir("/");
}

int child_func(void *arg) {
    pid_t pid;
    struct utsname uts;
    namespace_conf_t ns_conf = *(namespace_conf_t *)arg;

    if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL) == -1) {
        errP("make private failed\n");
    }

    int rv = sethostname(ns_conf.uts_name, strlen(ns_conf.uts_name));

    if (rv != 0) {
        errP("uts set failure");
    }

    if (uname(&uts) == -1) {
        errP("uts get failure");
    }

    pid = getpid();

    printf("Nodename in child is %s\n", uts.nodename);
    printf("Process id of the child in his namespace is %d\n", pid);

    char *rootfs = ns_conf.mount_root;

    if (mount(rootfs, rootfs, NULL, MS_REC | MS_BIND , NULL) == -1) {
        errP("binding new rootfs failed\n");
    }

    size_t tmp_size = strlen(rootfs) + strlen("/oldroot") + 1;
    char *rootfs_tmp = (char *)malloc(tmp_size);
    if (rootfs_tmp == NULL) {
        errP("malloc allocation failure");
    }
    snprintf(rootfs_tmp, tmp_size, "%s%s", rootfs, "/oldroot");

    if (mkdir(rootfs_tmp, 0755) == -1 && errno != EEXIST) {
        errP("binding tmp rootfs failed\n");
    }

    if (pivot_root(rootfs, rootfs_tmp) == -1) {
        errP("changing to a new root failed");
    }

    if (umount2("/oldroot", MNT_DETACH) == -1) {
        errP("umounting tmp rootfs failed\n");
    }

    free(rootfs_tmp);
    rootfs_tmp = NULL;

    if (mount("proc", "/proc", "proc", 0, NULL) == -1) {
        errP("proc mount failure\n");
    }

    printf("\n\n***************************\n");
    execvp(*ns_conf.command_start, ns_conf.command_start);

    errP("command call failure");

    return 0;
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
        errP("Can't remove stale leaf directory\n");
    }

    free(dir_path);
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

        int event_fd = _open_at(run_conf->leaf_fd, "cgroup.events", O_RDONLY, "Can't open cgroup event file descriptor\n");

        if (read(event_fd, populated_string, POPULATED_SIZE) != POPULATED_SIZE) {
            die("Can't read populated memory\n");
        }  

        close(event_fd);

        if (populated_string[10] == '1') {
            die("There is a container with the same name running\n");
        } else {
            printf("There is a stale container with the same name\n");
            close(run_conf->leaf_fd);
            _rmdir(run_conf);
            setup_leaf(run_conf, false);
        }

    }
}

static void wait_pid(int child_pid, runtime_t *run_conf) {
    (void)child_pid;
    (void)run_conf;
}

void cleanup(int child_pid, runtime_t *run_conf) {
    if (child_pid != -1) {
        wait_pid(child_pid, run_conf);
    }

    close(run_conf->leaf_fd);
    run_conf->leaf_fd = -1;
    _rmdir(run_conf);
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


int main(int argc, char **argv) {
    pid_t child_pid;
    struct utsname uts;
    cgroup_conf_t cgroup_conf;
    runtime_t run_conf;
    namespace_conf_t ns_conf; 

    conf_init(&run_conf, &cgroup_conf, &ns_conf);
    char *name_ptr = cgroup_conf.name;
    parse_conf(argc, argv, &run_conf, &cgroup_conf, &ns_conf);

    if (name_ptr != cgroup_conf.name) {
        free(name_ptr);
    }

    if (*ns_conf.command_start == NULL || ns_conf.mount_root == NULL || ns_conf.uts_name == NULL) {
        die("You didn't specify necessary options\n");
    }

    setup_root(&run_conf);
    setup_leaf(&run_conf, true);
    
    if (write_limits(&run_conf, &cgroup_conf) == -1) {
        die("Failed to write all necessary limits\n");
    }

    child_pid = clone(child_func, uts_stack + STACK_SIZE, SIGCHLD | CLONE_NEWUTS | CLONE_NEWPID | CLONE_NEWNS, &ns_conf);

    if (child_pid == -1) {
        errP("clone failure");
    }

    printf("Pid of a child process created by clone is %d\n", child_pid);

    if (uname(&uts) == -1) {
            errP("uts get failure");
    }

    printf("Nodename in parent is %s\n", uts.nodename);


    if (waitpid(child_pid, NULL, 0) == -1) {
        errP("wait failure");
    }

    printf("\nHERE IS OUR CONTAINER PROCESS DONE\n");
    printf("***************************\n");

    return 0;
}