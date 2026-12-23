# Networking

SE OpenOS can use an IPv4 network inside QEMU: ping, names, UDP, TCP, a small web client and a small web server.

**Nothing is encrypted.** There is no TLS, so there is no `https`. Anyone on the way can read and change what is sent, and a server cannot prove who it is. Never send passwords or private data.

## Try it

```sh
python3 tests/run_kernel_qemu.py --interactive      # or --screen; --no-net leaves the network out
```

```
net                                  address, counters, connections
run ping 10.0.2.2
run fetch http://example.org/        plain HTTP only
run serve 8080 &                     files under /www, or a built-in page
run netstat
```

In the shell, a web address can have up to 255 characters. A line at the `openos>` prompt holds 63.

## Who can reach whom

- Programs in SE OpenOS can reach whatever your computer can reach. This includes services that only listen on your own computer: the guest sees them at `10.0.2.2`. If you do not want that, switch Network off in the Windows app, or start with `--no-net` (also `windows\Run-Desktop.bat --no-net`).
- Nothing can reach SE OpenOS from outside. The runner forwards no port, so `serve` can only be visited from inside. Some tests forward one port, on `127.0.0.1` only.
- `127.0.0.1` inside SE OpenOS is SE OpenOS itself and works without a network device.

## For programs

A connection is a handle. `read`, `write` and `close` work as they do for files and pipes, and a connection can be given to a child as its input and output.

| Call | Does |
| --- | --- |
| `net_connect(address, port, timeout)` | TCP connection; timeout 0 means 20 seconds |
| `net_listen(port)`, `net_accept(handle, from)` | Wait for TCP connections |
| `net_udp(own_port, address, port)` | UDP. With an address, only for that partner, and `read` and `write` work |
| `net_send`, `net_receive` | One datagram of up to 1,472 bytes, to or from any address |
| `net_resolve(name, timeout)` | IPv4 address of a name |
| `net_ping(address, timeout)` | Time until the answer, in microseconds |
| `net_control(handle, NET_SET_TIMEOUT, ticks)` | Longest wait of one read, write or accept |
| `net_control(handle, NET_FINISH, 0)` | We send nothing more but still read |
| `net_status`, `net_list` | What `netstat` shows |

An address is one number: `10.0.2.2` is `0x0a000202`. Errors are in `kernel/syscall.h`, wrappers in `kernel/user/openos.h`.

- `read` returns 0 when the other side has finished. For UDP, 0 is an empty datagram.
- `write` returns when the data is stored in the kernel, not when it has arrived.
- `write` sends at most 512 bytes in one UDP datagram. `net_send` sends more.
- Closing a connection with unread data resets it, so that the other side does not think everything was read.
- A waiting call stops when the program is killed.

## Limits

| What | Limit |
| --- | --- |
| TCP connections held by programs | 16 for each program, 64 in total |
| Listening ports | 4 for each program, 16 in total |
| UDP sockets | 4 for each program, 32 in total, 11 waiting datagrams each |
| Memory for a TCP connection | 32 KiB: 16 KiB for each direction |
| Connections waiting to be accepted | 16 for each port, 32 in total |
| Callers that have not completed their call | 32, without buffers. More are answered with SYN cookies, which store nothing |
| Connections still finishing after `close` | 32, at most 60 seconds each |
| Names being resolved, pings under way | 8 each |
| Answers to strangers (ping, resets, corrections) | 200 a second |

A program also has only 8 handles, so it needs children to use 16 connections. Several programs together can use up the totals.

## What is missing

- IPv6, TLS, IP fragments (they are dropped), IP options (ignored), multicast.
- TCP window scaling, selective acknowledgement, time stamps and keep-alive. The 16 KiB window limits speed on slow links: at 100 ms, about 160 KiB a second. A connection whose partner vanishes silently stays open until the program gives up, so set a timeout.
- Errors sent by routers (ICMP) are ignored. A call to an unreachable address ends with a timeout.
- DNS asks one server for one IPv4 address. Answers are not remembered. A server's failure message leads to another question, so it can take 10 seconds to hear about it.
- One network device, found at the start. It has only been tested in QEMU.

## Security

Every packet is treated as hostile: lengths, checksums, positions and addresses are checked before use, and packets are copied before they are read, so the device cannot change them in between.

What this does not give you:

- Sequence numbers, ports and DNS numbers come from the kernel's random numbers. Those are strong only if QEMU has an entropy device (`-device virtio-rng-device`; the runner and the Windows app add one). Without it the kernel says `WEAK seed` when it starts, and somebody who can guess the moment of the start could guess the numbers.
- DHCP, ARP and DNS have no security of their own. A hostile machine on the same network can give false addresses.
- TCP's checksum is weak. Rare damage on the way can go unnoticed.
- `serve` shows everything under `/www` to every visitor. There are no passwords.

## For kernel developers

| File | Job |
| --- | --- |
| `net_dev.c` | Virtio driver and the network thread |
| `net_eth.c` | Ethernet, ARP |
| `net_ip.c` | IPv4, ping, packets to ourselves |
| `net_udp.c`, `net_dhcp.c`, `net_dns.c`, `net_tcp.c` | One protocol each |
| `net_sys.c` | System calls, handles, waiting |
| `net_cmd.c`, `selftest_net.c` | Console command, self-tests |

Which program may use the network is decided before `net_sys.c` is asked, in the table of system calls in `perm.c`: `net_status` and `net_list` need the permission `inspect`, because they show the connections of all programs, and every other call needs `network`. Without it the call fails with `E_PERM`. Handles are not asked about again: whoever gets a connection from its parent may `read` and `write` it. See [PERMISSIONS-AND-SIGNING.md](PERMISSIONS-AND-SIGNING.md).

`net_random()` takes the kernel's random numbers (`perm_random.c`). It is called with interrupts masked, first while the device is being started, so it never waits.

The protocol files run with interrupts masked (the kernel lock) and never wait. The network thread sleeps until the device interrupts, a program has something to send, or a timer is due.

New for everyone: `irq_attach(number, handler)` for device interrupts, `thread_block_until(channel, tick)` for waiting with a limit, and `virtq_interrupts`, `virtq_waiting`, `virtio_irq` and `virtio_quiet` for virtio drivers.

## Tests

```sh
python3 -m pytest -q tests/test_net.py                # protocol code on the host with memory checks
NET_FUZZ_FACTOR=20 python3 -m pytest -q tests/test_net.py   # longer
python3 tests/run_kernel_qemu.py --only net           # in QEMU, with servers on 127.0.0.1
python3 tests/kernel_planted_bugs.py net:             # do the tests notice bugs? (about an hour)
```

- `tests/fuzz_net.c` checks exact answers to exact packets, transfers over a link that loses, repeats, reorders and damages packets, and hostile packets.
- `tests/net_scenarios.py` runs the kernel against ordinary servers, through a bad link, and on a small hostile network written in Python with false DHCP and DNS answers, malformed packets and a SYN flood.

No test needs the internet. Real networks, real network cards and other operating systems as partners have not been tested; QEMU's user network and Python stand in for them.
