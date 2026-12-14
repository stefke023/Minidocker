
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

#include "macros.h"
#include "conf_parse.h"
 
#define STACK_SIZE (1024 * 1024)

static const char *minidock_path = "/sys/fs/cgroup/minidocker";
static const char *minidock_stc = "/sys/fs/cgroup/minidocker/cgroup.subtree_control";
static const char *root_stc = "/sys/fs/cgroup/cgroup.subtree_control";
static char uts_stack[STACK_SIZE];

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

static void write_file(const char *content, const char *file_path, const char *fail_message) {

    int fd;
    fd = open(file_path, O_WRONLY | O_CLOEXEC);
    if (fd == -1) {
        errP(fail_message);
    }

    if (write(fd, content, strlen(content)) != (ssize_t)strlen(content)) {
        errP(fail_message);
    }

    close(fd);
}

void setup_root(void) {
    
    errno = 0;
    int rv = mkdir(minidock_path, 0755);

    if (rv == -1 && errno != EEXIST) {
        errP("Can't create the cgroup minidocker directory\n");
    }

    write_file("+cpu +memory +pids", root_stc, "Can't write to root subtree control");
    write_file("+cpu +memory +pids", minidock_stc , "Can't write to minidock subtree control");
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

    setup_root();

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