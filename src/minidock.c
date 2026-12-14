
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
#include <ctype.h>
#include <limits.h>
#include <time.h>

#define _GNU_SOURCE
#include <getopt.h>

#define errP(err) do { \
    perror(err);\
    exit(EXIT_FAILURE); \
} while (0)

#define die(err) do { \
    fprintf(stderr, "%s", err); \
    exit(EXIT_FAILURE); \
} while(0)
 
#define STACK_SIZE (1024 * 1024)

#define NAME_SIZE 31

typedef struct
{
    char *name; 
    double cpus;
    unsigned long cpu_weight;
    unsigned long mem_max;
    unsigned long mem_high;
    unsigned long pid_max;
} cgroup_conf_t;

typedef struct
{
    char *name;
    int root_fd;
    int leaf_fd;
} runtime_t;

typedef struct 
{
    char *uts_name;
    char *mount_root;
    char **command_start;
} namespace_conf_t;


static const char *root_path = "/sys/fs/cgroup/minidocker";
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


void conf_init(runtime_t *run_conf, cgroup_conf_t *cgroup_conf, namespace_conf_t *ns_conf) {

    srand(time(NULL));
    unsigned long rand_num = rand();
    char *rand_name = (char *)calloc(NAME_SIZE, 1);
    sprintf(rand_name, "container_%lu", rand_num);
    

    run_conf->name = rand_name;
    run_conf->leaf_fd = -1; 
    run_conf->root_fd = -1;

    cgroup_conf->cpu_weight = 100;
    cgroup_conf->cpus = 1.0;
    cgroup_conf->mem_high = 1024 * 1024 * 1024;
    cgroup_conf->mem_max = 1024 * 1024 * 1024;
    cgroup_conf->name = rand_name;
    cgroup_conf->pid_max = 100;

    ns_conf->command_start = NULL;
    ns_conf->mount_root = NULL;
    ns_conf->uts_name = NULL;

}

static unsigned long parse_ulong(const char *arg, unsigned long min, unsigned long max) {
    char *end;
    errno = 0;
    if (!isdigit((unsigned char)*arg)) {
        die("Can't pass a character as a num\n");
    }
    unsigned long val = strtoul(arg, &end, 10);
    if (errno == ERANGE || *end != '\0' || val < min || val > max) {
        die("Invalid unsigned long given\n");
    }
    return val;
}

unsigned long parse_memory(const char *arg) {
    
    unsigned long multiplier;
    unsigned long num; 

    if (strlen(arg) == 0) {
        die("Invalid memory value given\n");
    }

    switch (tolower(arg[strlen(arg) - 1]))
    {
    case 'b':
        multiplier = 1;
        break;
    case 'k':
        multiplier = 1024;
        break;
    
    case 'm':
        multiplier = 1024 * 1024;
        break; 
    case 'g':
        multiplier = 1024 * 1024 * 1024;
        break;
    
    default:
        die("Invalid multiplier given\n");
        break;
    }

    char *arg_num = (char *)malloc(strlen(arg));
    if (arg_num == NULL) {
        errP("No memory for argument number\n");
    }

    memcpy(arg_num, arg, strlen(arg));
    arg_num[strlen(arg) - 1] = '\0';

    num = parse_ulong(arg_num, 1, ULONG_MAX / multiplier);

    free(arg_num);

    return num * multiplier;

}

void parse_conf(int argc, char **argv, runtime_t *run_conf, cgroup_conf_t *cgroup_conf, namespace_conf_t *ns_conf) {

    struct option long_options[] = {
        {"name", required_argument, NULL, 'n'},
        {"cpu_weight", required_argument, NULL, 'w'},
        {"cpus", required_argument, NULL, 'c'},
        {"mem_max", required_argument, NULL, 'm'}, 
        {"mem_high", required_argument, NULL, 'h'}, 
        {"pid_max", required_argument, NULL, 'p'}, 
        {"root", required_argument, NULL, 'r'},
        {"uts_name", required_argument, NULL, 'u'},
        {0, 0, 0, 0}
    };

    int opt;
    char *end_ptr;

    while ((opt = getopt_long(argc, argv, "+n:w:c:m:h:p:r:u:", long_options, NULL)) != -1) {
        switch (opt)
        {
        case 'n':
            run_conf->name = optarg;
            cgroup_conf->name = optarg;
            break;

        case 'w':
            cgroup_conf->cpu_weight = parse_ulong(optarg, 1, 10000);
            break;
        
        case 'c':
            if (!isdigit((unsigned char)*optarg)) {
                die("Can't put a character in double number\n");
            }

            cgroup_conf->cpus = strtod(optarg, &end_ptr);

            if (cgroup_conf->cpus > sysconf(_SC_NPROCESSORS_ONLN) || *end_ptr != '\0') {
                die("Invalid cpu max\n");
            }

            break; 
        
        case 'm': 
            cgroup_conf->mem_max = parse_memory(optarg);
            break;
        
        case 'h':
            cgroup_conf->mem_high = parse_memory(optarg);
            break;
        
        case 'p':
            cgroup_conf->pid_max = parse_ulong(optarg, 1, 100000);
            break;
        
        case 'r':
            ns_conf->mount_root = optarg;
            break;

        case 'u':
            ns_conf->uts_name = optarg;
            break;

        default:
            die("Argument in command line not recognised\n");
            break;
        }
    }

    if (cgroup_conf->mem_high > cgroup_conf->mem_max) {
        die("Memory high can't be bigger than memory max\n");
    }

    ns_conf->command_start = &argv[optind];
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