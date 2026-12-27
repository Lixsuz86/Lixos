#ifndef LIXOS_DEVFS_H
#define LIXOS_DEVFS_H

#include "vfs.h"

// Create the /dev virtual device filesystem root directory node
vfs_node *devfs_create_root(void);

#endif // LIXOS_DEVFS_H
