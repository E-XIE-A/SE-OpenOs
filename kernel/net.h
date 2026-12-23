/* Networking. The protocol files (net_eth, net_ip, net_udp, net_dhcp, net_dns, net_tcp) use only this
 * header, so tests/fuzz_net.c can run the same code on a normal computer.
 * Every byte that arrives is hostile. All functions here run with interrupts masked (the kernel lock)
 * and never wait; net_sys.c does the waiting. Addresses and ports are plain numbers, not wire order. */
#ifndef SE_OPENOS_NET_H
#define SE_OPENOS_NET_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "syscall.h"

void *memset(void *dst, int value, size_t n);
void *memcpy(void *dst, const void *src, size_t n);

/* ---- provided by net_dev.c and net_sys.c, or by the test program ---- */
uint64_t net_now(void);                     /* milliseconds, in steps of 10 */
uint64_t net_random(void);                  /* weak symbol in net_sys.c: replace it with a real random source */
void net_wake(const void *channel);         /* whoever waits for this object should look again */
void net_kick(void);                        /* the network thread has work */
bool net_dev_send(const uint8_t *frame, size_t n);      /* copies; false if the queue is full */
bool net_dev_room(void);                    /* enough space for a segment and a few acknowledgements? */
uint8_t *net_page_new(void);                /* 16 KiB of zeros, or NULL */
void net_page_free(uint8_t *page);

#define NET_NEVER UINT64_MAX
#define NET_WAIT  (-1000)                   /* nothing yet: wait and ask again. Never leaves the kernel. */
#define NET_BUFFER 16384u
#define NET_LOCALHOST 0x7f000001u
#define ETH_HEAD 14u
#define IP_HEAD  20u
#define UDP_HEAD 8u
#define TCP_HEAD 20u
#define NET_MTU  1500u
#define NET_FRAME_MAX (ETH_HEAD + NET_MTU)

static inline uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static inline uint32_t get32(const uint8_t *p) { return (uint32_t)get16(p) << 16 | get16(p + 2); }
static inline void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void put32(uint8_t *p, uint32_t v) { put16(p, v >> 16); put16(p + 2, v & 0xffff); }
static inline uint64_t net_min(uint64_t a, uint64_t b) { return a < b ? a : b; }

/* ---- the interface ---- */
struct net_if { bool device; uint8_t mac[6]; uint32_t addr, mask, gateway, dns; };     /* addr 0 = none yet */
extern struct net_if net_if;
extern struct net_counters net_count;
extern uint8_t net_frame[NET_FRAME_MAX];    /* the one place where outgoing packets are built */
#define NET_IP_DATA (net_frame + ETH_HEAD + IP_HEAD)

/* ---- net_eth.c ---- */
void net_eth_input(const uint8_t *frame, size_t n);
bool net_eth_send(uint32_t next_hop, size_t ip_length);     /* the packet is in net_frame */
void net_arp_flush(void);
uint64_t net_arp_timers(uint64_t now);

/* ---- net_ip.c ---- */
uint64_t net_hash(const uint64_t key[2], const uint64_t *words, int count);      /* SipHash-2-4 */
uint32_t net_sum(uint32_t sum, const uint8_t *p, size_t n);
uint16_t net_sum_end(uint32_t sum);
uint32_t net_pseudo_sum(uint32_t src, uint32_t dst, uint8_t protocol, size_t n);
bool net_is_ours(uint32_t addr);
bool net_can_reach(uint32_t addr);          /* is there a way out for it now? */
uint32_t net_source_for(uint32_t dst);
bool net_unicast(uint32_t addr);
void net_ip_input(const uint8_t *p, size_t n, bool broadcast, bool loop);
bool net_ip_send(uint32_t src, uint32_t dst, uint8_t protocol, size_t n);      /* n bytes are at NET_IP_DATA */
bool net_room(uint32_t dst);
bool net_reply_allowed(void);               /* limits answers nobody asked for: 200 per second */
bool net_loop_step(void);                   /* deliver one packet we sent to ourselves; false if none */
extern unsigned net_test_loss;              /* test hook: percent of such packets that get lost */

struct net_ping { bool used, answered; uint16_t id, seq; uint32_t addr; };
struct net_ping *net_ping_start(uint32_t addr);     /* NULL: too many at once */

/* ---- net_udp.c ---- */
#define NET_UDP_MAX (NET_MTU - IP_HEAD - UDP_HEAD)
#define NET_UDP_SOCKETS 32
#define NET_UDP_PER_PROCESS 4
struct net_datagram { uint32_t addr; uint16_t port, length; uint8_t data[NET_UDP_MAX]; };
#define NET_UDP_QUEUE (NET_BUFFER / sizeof(struct net_datagram))
struct net_udp { int refs; uint64_t owner, timeout; uint32_t raddr; uint16_t port, rport; unsigned first, count; struct net_datagram *queue; };
void net_udp_input(uint32_t src, uint32_t dst, const uint8_t *p, size_t n, bool broadcast);
bool net_udp_send_raw(uint32_t src, uint16_t sport, uint32_t dst, uint16_t dport, size_t n);    /* data at NET_IP_DATA + 8 */
int net_udp_open(uint64_t owner, uint16_t port, uint32_t raddr, uint16_t rport, struct net_udp **out);
int64_t net_udp_send(struct net_udp *u, uint32_t dst, uint16_t port, const void *data, size_t n);
int64_t net_udp_receive(struct net_udp *u, void *data, size_t n, uint32_t *src, uint16_t *port);
void net_udp_release(struct net_udp *u);
bool net_udp_port_free(uint16_t port);
uint16_t net_udp_random_port(void);
bool net_udp_entry(int index, struct net_entry *out);

/* ---- net_dhcp.c ---- */
void net_dhcp_start(void);
void net_dhcp_input(const uint8_t *p, size_t n);
uint64_t net_dhcp_timers(uint64_t now);
uint64_t net_lease_left(void);              /* seconds; NET_NEVER = does not end */
extern char net_dhcp_changed;               /* channel: we may have an address now */

/* ---- net_dns.c ---- */
#define NET_DNS_QUERIES 8
#define NET_NAME_WIRE 255
struct net_query { bool used, done; int error; uint16_t id, port, length; uint32_t server, addr; int tries; uint64_t next; uint8_t name[NET_NAME_WIRE]; };
bool net_parse_addr(const char *s, uint32_t *addr);
int net_dns_start(const char *name, struct net_query **out);
bool net_dns_input(uint32_t src, uint16_t sport, uint16_t dport, const uint8_t *p, size_t n);  /* true: the port was ours */
uint64_t net_dns_timers(uint64_t now);

/* ---- net_tcp.c ---- */
#define NET_TCP_TABLE 160
#define NET_TCP_LIVE 64                     /* connections that programs hold, all together */
#define NET_TCP_PER_PROCESS 16
#define NET_TCP_PENDING 32                  /* complete but not accepted yet: all together, and for one port */
#define NET_TCP_BACKLOG 16
#define NET_TCP_HALF_OPEN 32                /* they have not answered our SYN-ACK; no buffers yet. When full: SYN cookies */
#define NET_TCP_LEAVING 32                  /* closed by the program, still finishing */
#define NET_LISTENERS 16
#define NET_LISTENERS_PER_PROCESS 4
#define NET_TCP_RANGES 8
struct net_listener { int refs; uint64_t owner, timeout; uint16_t port; };
struct net_range { uint32_t start, end; };
struct net_tcp {
    bool used;
    uint8_t state;                          /* enum net_state */
    int refs, error;                        /* error: why it ended, 0 = normally */
    uint64_t owner, born, timeout;
    struct net_listener *listener;          /* set until a program accepts it */
    uint32_t laddr, raddr;
    uint16_t lport, rport, mss;
    /* sending: tx holds everything from una on, sent or not */
    uint32_t iss, una, nxt, max, wnd, wl1, wl2;
    uint8_t *tx, *rx;
    uint32_t tx_first, tx_len;
    bool closing, fin_acked, want_out, want_ack;
    uint32_t cwnd, ssthresh, recover;
    bool recovering;
    unsigned dupacks, retries, shift;
    uint32_t srtt, rttvar, rto, timed_seq;
    bool timing;
    uint64_t timed_at, timer, end;          /* timer: send again or probe; end: give up or leave */
    /* receiving: rx is a ring; data that came too early is already in place, listed in range */
    uint32_t irs, rcv_nxt, rcv_edge;        /* rcv_edge: end of the window the other side knows */
    uint32_t rx_first, rx_len;
    unsigned ranges;
    struct net_range range[NET_TCP_RANGES];
    bool fin_seen, fin_done;
    uint32_t fin_seq;
};
extern struct net_tcp net_conns[NET_TCP_TABLE];
extern struct net_listener net_listeners[NET_LISTENERS];
void net_tcp_input(uint32_t src, uint32_t dst, const uint8_t *p, size_t n);
int net_tcp_connect(uint64_t owner, uint32_t addr, uint16_t port, struct net_tcp **out);    /* then wait for NET_ESTABLISHED */
int net_tcp_connected(const struct net_tcp *c);     /* 0, NET_WAIT or an error */
int net_tcp_listen(uint64_t owner, uint16_t port, struct net_listener **out);
int net_tcp_accept(uint64_t owner, struct net_listener *l, struct net_tcp **out);
int64_t net_tcp_receive(struct net_tcp *c, void *buf, size_t n);
int64_t net_tcp_send(struct net_tcp *c, const void *buf, size_t n);
void net_tcp_finish(struct net_tcp *c);     /* no more data from us; reading still works */
void net_tcp_release(struct net_tcp *c);
void net_listener_release(struct net_listener *l);
uint64_t net_tcp_timers(uint64_t now);
bool net_tcp_output(void);                  /* false: the device queue is full, call again soon */
void net_tcp_address_lost(void);

/* ---- net_sys.c, net_dev.c, net_cmd.c, selftest_net.c: kernel only ---- */
struct process;
void net_init(void);
bool net_ready(void);                       /* a device and an address */
bool net_allowed(void);                     /* weak symbol, always true: may the current process use the network? */
int64_t net_syscall(struct process *p, uint64_t pid, uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
bool net_entry_at(uint64_t index, struct net_entry *out);
void net_status_get(struct net_status *out);
bool net_command(char *line);
void selftest_net(void (*check)(bool ok, const char *name));
#endif
