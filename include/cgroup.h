#ifndef CGROUP_H
#define CGROUP_H

#include "conf_parse.h"
#include <stdbool.h>

int write_file(const char *content, const char *file_path, int dir_fd);
void setup_root(runtime_t *run_conf);
void setup_leaf(runtime_t *run_conf, bool first);
int write_limits(runtime_t *run_conf, cgroup_conf_t *cgroup_conf);
void cleanup(int child_pid, runtime_t *run_conf);

#endif