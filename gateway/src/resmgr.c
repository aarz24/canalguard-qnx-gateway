/*
 * resmgr.c - /dev/canalguard: the gateway's state as files, served by a QNX
 * resource manager inside canalguardd.
 *
 *   status  JSON snapshot:            cat /dev/canalguard/status
 *           devctl(DCMD_CANALGUARD_STATUS) on it returns the same snapshot as a
 *           cg_status_t (used by cg-cloud)
 *   stats   the same, as plain text:  cat /dev/canalguard/stats
 *   ctl     write "reset" to clear the counters and latency histograms
 *
 * Every open, read, write and devctl is a QNX message handled by the cg-resmgr
 * thread. Its channel has no fixed priority, so QNX runs each request at the
 * priority of the client that sent it: a priority-10 `cat` is handled at 10 and
 * can't take CPU time from the priority-50 alert thread. Each open file gets its
 * own snapshot, taken at the first read, so a reader always sees consistent data.
 */
/* Our own OCB type: must be defined before any QNX resmgr header is included. */
struct cg_ocb;
#define IOFUNC_OCB_T struct cg_ocb
#define RESMGR_OCB_T struct cg_ocb

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/stat.h>

#include "resmgr.h"

#define SNAPSHOT_MAX 8192

struct cg_ocb {
    iofunc_ocb_t hdr; /* must be first */
    char        *buf; /* snapshot text for this open file */
    size_t       len;
};

static iofunc_attr_t          attr_status, attr_stats, attr_ctl;
static resmgr_connect_funcs_t connect_funcs;
static resmgr_io_funcs_t      io_funcs;
static cg_resmgr_hooks_t      hooks;

static struct cg_ocb *ocb_calloc(resmgr_context_t *ctp, iofunc_attr_t *attr)
{
    (void)ctp;
    (void)attr;
    return calloc(1, sizeof(struct cg_ocb));
}

static void ocb_free(struct cg_ocb *ocb)
{
    free(ocb->buf);
    free(ocb);
}

static iofunc_funcs_t ocb_funcs = { _IOFUNC_NFUNCS, ocb_calloc, ocb_free, NULL, NULL, NULL };
static iofunc_mount_t mount_info = { 0, 0, 0, 0, &ocb_funcs, NULL, 0, 0, 0, { 0, 0, 0, 0 } };

static int take_snapshot(struct cg_ocb *ocb)
{
    cg_status_t *s = malloc(sizeof *s);
    char *buf = malloc(SNAPSHOT_MAX);
    if (!s || !buf) {
        free(s);
        free(buf);
        return ENOMEM;
    }
    hooks.snapshot(s);
    int n = (ocb->hdr.attr == &attr_stats) ? cg_status_text(s, buf, SNAPSHOT_MAX)
                                           : cg_status_json(s, buf, SNAPSHOT_MAX);
    free(s);
    if (n < 0) {
        free(buf);
        return EOVERFLOW;
    }
    ocb->buf = buf;
    ocb->len = (size_t)n;
    return EOK;
}

static int cg_read(resmgr_context_t *ctp, io_read_t *msg, struct cg_ocb *ocb)
{
    int status = iofunc_read_verify(ctp, msg, &ocb->hdr, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;
    if (ocb->hdr.attr == &attr_ctl)
        return EBADF;
    if (!ocb->buf && (status = take_snapshot(ocb)) != EOK)
        return status;

    size_t off = (ocb->hdr.offset < 0 || (uint64_t)ocb->hdr.offset > ocb->len) ? ocb->len : (size_t)ocb->hdr.offset;
    size_t n = ocb->len - off;
    if (n > msg->i.nbytes)
        n = msg->i.nbytes;
    ocb->hdr.offset += (off_t)n;
    if (n)
        ocb->hdr.attr->flags |= IOFUNC_ATTR_ATIME;
    _IO_SET_READ_NBYTES(ctp, n);
    return _RESMGR_PTR(ctp, ocb->buf + off, n);
}

static int cg_write(resmgr_context_t *ctp, io_write_t *msg, struct cg_ocb *ocb)
{
    int status = iofunc_write_verify(ctp, msg, &ocb->hdr, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;
    if (ocb->hdr.attr != &attr_ctl)
        return EBADF; /* status and stats are read-only */

    size_t n = msg->i.nbytes;
    char cmd[32];
    size_t k = n < sizeof cmd - 1 ? n : sizeof cmd - 1;
    if (k && resmgr_msgread(ctp, cmd, k, sizeof msg->i) != (ssize_t)k)
        return EIO;
    cmd[k] = '\0';
    while (k && (cmd[k - 1] == '\n' || cmd[k - 1] == '\r' || cmd[k - 1] == ' '))
        cmd[--k] = '\0';
    if (strcmp(cmd, "reset") != 0)
        return EINVAL;
    hooks.reset();
    _IO_SET_WRITE_NBYTES(ctp, n);
    ocb->hdr.attr->flags |= IOFUNC_ATTR_MTIME | IOFUNC_ATTR_CTIME;
    return EOK;
}

static int cg_devctl(resmgr_context_t *ctp, io_devctl_t *msg, struct cg_ocb *ocb)
{
    int status = iofunc_devctl_default(ctp, msg, &ocb->hdr);
    if (status != _RESMGR_DEFAULT)
        return status;
    if (msg->i.dcmd != DCMD_CANALGUARD_STATUS)
        return ENOSYS;
    if (ocb->hdr.attr != &attr_status)
        return ENOTTY;
    cg_status_t *out = _DEVCTL_DATA(msg->o);
    hooks.snapshot(out);
    memset(&msg->o, 0, sizeof msg->o);
    msg->o.nbytes = sizeof *out;
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o + sizeof *out);
}

static void *resmgr_loop(void *arg)
{
    dispatch_context_t *ctp = arg;
    for (;;) {
        dispatch_context_t *next = dispatch_block(ctp);
        if (!next)
            continue; /* interrupted */
        ctp = next;
        dispatch_handler(ctp);
    }
    return NULL;
}

int cg_resmgr_start(const char *dir, const cg_resmgr_hooks_t *h)
{
    hooks = *h;
    dispatch_t *dpp = dispatch_create();
    if (!dpp)
        return -1;

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = cg_read;
    io_funcs.write = cg_write;
    io_funcs.devctl = cg_devctl;

    iofunc_attr_init(&attr_status, S_IFREG | 0444, NULL, NULL);
    iofunc_attr_init(&attr_stats, S_IFREG | 0444, NULL, NULL);
    iofunc_attr_init(&attr_ctl, S_IFREG | 0200, NULL, NULL);
    attr_status.mount = &mount_info;
    attr_stats.mount = &mount_info;
    attr_ctl.mount = &mount_info;

    resmgr_attr_t ra;
    memset(&ra, 0, sizeof ra);
    ra.nparts_max = 1;
    ra.msg_max_size = 4096; /* room for io_devctl_t + cg_status_t */

    const struct {
        const char    *name;
        iofunc_attr_t *attr;
    } files[] = { { "status", &attr_status }, { "stats", &attr_stats }, { "ctl", &attr_ctl } };
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        char path[PATH_MAX];
        snprintf(path, sizeof path, "%s/%s", dir, files[i].name);
        if (resmgr_attach(dpp, &ra, path, _FTYPE_ANY, 0, &connect_funcs, &io_funcs, files[i].attr) == -1)
            return -1;
    }

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (!ctp)
        return -1;
    pthread_t t;
    int rc = pthread_create(&t, NULL, resmgr_loop, ctp);
    if (rc != 0) {
        errno = rc;
        return -1;
    }
    pthread_setname_np(t, "cg-resmgr");
    return 0;
}
