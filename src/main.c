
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
#include <linux/version.h>
#include <linux/sched.h>   


#include "macros.h"
#include "conf_parse.h"
#include "cgroup.h" 

#define LINUX_KERNEL_MODERN (LINUX_VERSION_CODE >= KERNEL_VERSION(5, 3, 0))
#define PID_LEN 41
#define MSG_SIZE 34
#define STACK_SIZE (1024 * 1024)
static char uts_stack[STACK_SIZE];
static char pid_s[PID_LEN];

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

    if (!LINUX_KERNEL_MODERN) {
        char pipe_msg[MSG_SIZE];
        int rv = read(ns_conf.pipe_fd, pipe_msg, MSG_SIZE);
        close(ns_conf.pipe_fd);
        if (rv != 6 || strncmp(pipe_msg, "ADDED", MSG_SIZE)) {
            return 0;
        }
    }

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


int main(int argc, char **argv) {
    pid_t child_pid = -1;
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

    if (!LINUX_KERNEL_MODERN) {
        int pipes[2];
        int rv;

        if (pipe(pipes) == -1) {
            errP("Can't create pipes for notification for a cgroup\n");
        }
        
        ns_conf.pipe_fd = pipes[0];
        child_pid = clone(child_func, uts_stack + STACK_SIZE, SIGCHLD | CLONE_NEWUTS | CLONE_NEWPID | CLONE_NEWNS, &ns_conf);
        
        if (child_pid == -1) {
            errP("clone failure");
        }

        snprintf(pid_s, PID_LEN, "%d", child_pid);

        if (write_file(pid_s, "cgroup.procs", run_conf.leaf_fd) == -1) {
            rv = write(pipes[1], "NOT ADDED", 10);
            (void)rv;
            close(pipes[1]);
            errP("We couldn't write pid to cgroup procs\n");
        }


        rv = write(pipes[1], "ADDED", 6);
        close(pipes[1]);
        if (rv != 6) { 
            kill(child_pid, SIGKILL);
            die("We couldn't write the message correctly\n"); 
        }
    } 
    else {
        struct clone_args args = {
            .flags = CLONE_INTO_CGROUP | CLONE_NEWUTS | CLONE_NEWPID | CLONE_NEWNS,
            .cgroup = run_conf.leaf_fd,
            .exit_signal = SIGCHLD,
        };

        child_pid = syscall(SYS_clone3, &args, sizeof(args));

        if (child_pid == -1) {
            errP("clone failure");
        }

        if (child_pid == 0) {
            exit(child_func(&ns_conf));
        }
    }

    printf("Pid of a child process created by clone is %d\n", child_pid);

    if (uname(&uts) == -1) {
            errP("uts get failure");
    }

    printf("Nodename in parent is %s\n", uts.nodename);


    cleanup(child_pid, &run_conf);

    printf("\nHERE IS OUR CONTAINER PROCESS DONE\n");
    printf("***************************\n");

    return 0;
}