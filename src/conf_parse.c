#define _GNU_SOURCE
#include <getopt.h>

#include <ctype.h>
#include <limits.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>

#include "macros.h"
#include "conf_parse.h"

#define NAME_SIZE 31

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

static unsigned long parse_memory(const char *arg) {
    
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
    ns_conf->pipe_fd = -1;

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
            
            if (optarg[0] == '\0' || strchr(optarg, '.') != NULL || strchr(optarg, '/') != NULL) {
                die("Invalid name given\n");
            }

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

