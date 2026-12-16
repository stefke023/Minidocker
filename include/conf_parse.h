#ifndef CONF_PARSE_H
#define CONF_PARSE_H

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
    int pipe_fd;
} namespace_conf_t;


void conf_init(runtime_t *run_conf, cgroup_conf_t *cgroup_conf, namespace_conf_t *ns_conf);
void parse_conf(int argc, char **argv, runtime_t *run_conf, cgroup_conf_t *cgroup_conf, namespace_conf_t *ns_conf);

#endif