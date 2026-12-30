/*
 * RISC-V AIA simulator socket
 *
 * The APLIC and the IMSIC use this file when their "sim" property is set.
 * Every access becomes a message to an external simulator, and QEMU waits
 * for the answer. The simulator can also change the interrupt lines of the
 * harts. Everything runs under the BQL, so there is only one request at a
 * time.
 */

#include "qemu/osdep.h"
#include "qemu/error-report.h"
#include "qemu/log.h"
#include "qemu/main-loop.h"
#include "system/cpu-timers.h"
#include "system/reset.h"
#include "system/runstate.h"
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include "hw/intc/riscv_aia_sim.h"

#define MAX_HARTS      64
#define MAX_SOURCES    1023

/* One attempt to connect every 100 ms, the simulator may start later */
#define CONNECT_TRIES  100

/* Pause after a CSR access, in microseconds */
#define PAUSE_US       20

/* Connection to the simulator, -1 = not connected */
static int sim_fd = -1;

/* Interrupt lines of each hart: [0] machine, [1] supervisor, NULL = not ours */
static qemu_irq *sim_lines[MAX_HARTS][2];

/* Level of each source wire, as the simulator knows it */
static bool sim_wires[MAX_SOURCES + 1];

static unsigned sim_imsics;
static unsigned sim_resets;

/* The simulator has gone, QEMU cannot go on without the AIA */
static G_NORETURN void sim_lost(void)
{
    error_report("aia-sim: the simulator has gone");
    exit(1);
}

/* Read one whole message, wait if it is not there yet */
static void sim_recv(struct aia_msg *msg)
{
    char *p = (char *)msg;
    size_t left = sizeof(*msg);

    while (left > 0) {
        ssize_t n = recv(sim_fd, p, left, 0);

        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            sim_lost();
        }
        p += n;
        left -= n;
    }
}

/* MSG_IRQ: set the interrupt line of a hart */
static void sim_set_line(const struct aia_msg *msg)
{
    int file = msg->priv == AIA_PRIV_M ? 0 : 1;

    if (msg->hart < MAX_HARTS && sim_lines[msg->hart][file]) {
        qemu_set_irq(*sim_lines[msg->hart][file], msg->data != 0);
    }
}

/*
 * Send one request and wait for its answer, which replaces the request.
 * Interrupt lines that change before the answer are set at once.
 *
 * The guest clock is stopped while we wait. Otherwise a slow simulator
 * looks like a slow CPU, and Linux gives up on starting a hart.
 */
static void sim_request(struct aia_msg *msg)
{
    const char *p = (const char *)msg;
    size_t left = sizeof(*msg);
    bool running = runstate_is_running();

    g_assert(bql_locked());
    if (running) {
        cpu_disable_ticks();
    }
    while (left > 0) {
        ssize_t n = send(sim_fd, p, left, MSG_NOSIGNAL);

        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            sim_lost();
        }
        p += n;
        left -= n;
    }

    for (;;) {
        sim_recv(msg);
        if (msg->kind == MSG_ANSWER) {
            if (running) {
                cpu_enable_ticks();
            }
            return;
        }
        if (msg->kind == MSG_IRQ) {
            sim_set_line(msg);
        }
    }
}

/*
 * Called by the main loop when a MSG_IRQ comes and no request is waiting.
 * A CPU may have read the message already, so look first.
 */
static void sim_readable(void *opaque)
{
    struct pollfd pfd = { .fd = sim_fd, .events = POLLIN };
    struct aia_msg msg;

    while (poll(&pfd, 1, 0) > 0) {
        sim_recv(&msg);
        if (msg.kind == MSG_IRQ) {
            sim_set_line(&msg);
        }
    }
}

/*
 * Called at every reset of the board. The first one is the start of QEMU,
 * a second one is not supported: no message resets the design.
 */
static void sim_reset(void *opaque)
{
    if (sim_resets++ > 0) {
        error_report("aia-sim: a reset of the board is not supported");
        exit(1);
    }
}

/* Connect to the simulator, only for the first device */
static void sim_connect(const char *path)
{
    struct sockaddr_un addr = { .sun_family = AF_UNIX };

    if (sim_fd >= 0) {
        return;
    }
    if (strlen(path) >= sizeof(addr.sun_path)) {
        error_report("aia-sim: the path is too long: %s", path);
        exit(1);
    }
    strcpy(addr.sun_path, path);

    for (int i = 0; i < CONNECT_TRIES; i++) {
        sim_fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (sim_fd >= 0 &&
            connect(sim_fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
            qemu_set_fd_handler(sim_fd, sim_readable, NULL, NULL);
            qemu_register_reset(sim_reset, NULL);
            return;
        }
        close(sim_fd);
        g_usleep(100 * 1000);
    }
    error_report("aia-sim: no simulator at %s", path);
    exit(1);
}

/*
 * Tell the simulator about one device and its size. Stop QEMU if the design
 * has another size or another message version.
 * Returns true if the design has this device.
 */
static bool sim_hello(uint32_t is_imsic, uint32_t hart, uint32_t priv,
                      uint32_t size)
{
    struct aia_msg msg = { .kind = MSG_HELLO, .hart = hart, .priv = priv,
                           .addr = is_imsic, .data = size,
                           .mask = AIA_MSG_VERSION };

    sim_request(&msg);
    if (msg.status == AIA_REFUSED && msg.data == size) {
        error_report("aia-sim: the simulator has another message version,"
                     " QEMU has %d", AIA_MSG_VERSION);
        exit(1);
    }
    if (msg.status == AIA_REFUSED) {
        error_report("aia-sim: %s: QEMU has %u %s, the design has %" PRIu64,
                     is_imsic ? "IMSIC" : "APLIC", size,
                     is_imsic ? "identities" : "sources", msg.data);
        exit(1);
    }
    return msg.status == AIA_OK;
}

/*
 * Connect one APLIC domain. A design without a supervisor domain is allowed.
 * In MSI mode the IMSICs must use the simulator too, because the design's
 * APLIC sends its MSIs inside the simulator.
 */
void riscv_aia_sim_aplic_init(const char *path, uint32_t priv,
                              uint32_t num_sources, uint32_t hartid_base,
                              uint32_t num_harts, qemu_irq *lines,
                              bool msimode)
{
    if (msimode && sim_imsics == 0) {
        error_report("aia-sim: with aia=aplic-imsic, riscv.imsic needs the"
                     " property sim too");
        exit(1);
    }
    sim_connect(path);
    if (!sim_hello(0, 0, priv, num_sources) && priv == AIA_PRIV_M) {
        error_report("aia-sim: the design has no APLIC");
        exit(1);
    }
    for (uint32_t i = 0; lines && i < num_harts; i++) {
        g_assert(hartid_base + i < MAX_HARTS);
        sim_lines[hartid_base + i][priv == AIA_PRIV_M ? 0 : 1] = &lines[i];
    }
}

/* Connect one interrupt file, machine or supervisor level */
void riscv_aia_sim_imsic_init(const char *path, uint32_t hart, uint32_t priv,
                              uint32_t num_ids, qemu_irq *line)
{
    sim_connect(path);
    if (!sim_hello(1, hart, priv, num_ids)) {
        error_report("aia-sim: the design has no IMSIC for hart %u", hart);
        exit(1);
    }
    g_assert(hart < MAX_HARTS);
    sim_lines[hart][priv == AIA_PRIV_M ? 0 : 1] = line;
    sim_imsics++;
}

/* Register accesses. A refused access reads 0 and is logged. */
uint64_t riscv_aia_sim_read(uint32_t kind, uint32_t hart, uint32_t priv,
                            uint64_t addr)
{
    struct aia_msg msg = { .kind = kind, .hart = hart, .priv = priv,
                           .addr = addr };

    BQL_LOCK_GUARD();
    sim_request(&msg);
    if (msg.status != AIA_OK) {
        qemu_log_mask(LOG_GUEST_ERROR, "aia-sim: read of offset 0x%" PRIx64
                      " refused\n", addr);
        return 0;
    }
    return msg.data;
}

void riscv_aia_sim_write(uint32_t kind, uint32_t hart, uint32_t priv,
                         uint64_t addr, uint64_t data)
{
    struct aia_msg msg = { .kind = kind, .hart = hart, .priv = priv,
                           .addr = addr, .data = data };

    BQL_LOCK_GUARD();
    sim_request(&msg);
    if (msg.status != AIA_OK) {
        qemu_log_mask(LOG_GUEST_ERROR, "aia-sim: write of offset 0x%" PRIx64
                      " refused\n", addr);
    }
}

/* A source wire of the APLIC, sent only when the level changes */
void riscv_aia_sim_wire(uint32_t source, bool level)
{
    BQL_LOCK_GUARD();
    g_assert(source <= MAX_SOURCES);
    if (sim_wires[source] == level) {
        return;
    }
    sim_wires[source] = level;
    riscv_aia_sim_write(MSG_WIRE, 0, AIA_PRIV_M, source, level);
}

/*
 * One access to mireg, mtopei, sireg or stopei. Returns -EINVAL if the design
 * refuses it, then the hart takes an illegal instruction trap.
 *
 * The short pause at the end lets the other harts take the BQL.
 */
int riscv_aia_sim_csr(uint32_t hart, uint32_t priv, uint32_t select,
                      uint64_t *val, uint64_t new_val, uint64_t wr_mask)
{
    struct aia_msg msg = { .kind = MSG_CSR, .hart = hart, .priv = priv,
                           .addr = select, .data = new_val, .mask = wr_mask };

    {
        BQL_LOCK_GUARD();
        sim_request(&msg);
    }
    g_usleep(PAUSE_US);

    if (msg.status != AIA_OK) {
        return -EINVAL;
    }
    if (val) {
        *val = msg.data;
    }
    return 0;
}
