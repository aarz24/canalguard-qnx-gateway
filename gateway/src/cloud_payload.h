#ifndef CLOUD_PAYLOAD_H
#define CLOUD_PAYLOAD_H

#include "cg_status.h"

/* Never substitute a different online node when the pinned node goes silent. */
const cg_node_status_t *cg_cloud_node(const cg_status_t *s, uint8_t node_id);
int cg_cloud_payload(const cg_status_t *s, const cg_node_status_t *n, char *buf, size_t len);

#endif
