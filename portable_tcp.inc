#ifndef ZIRAN_PORTABLE_TCP_INC
#define ZIRAN_PORTABLE_TCP_INC

/* Emit after the shared descriptor table and stream provider. Pass only
 * decoded numeric endpoints and booleans across the host boundary. */
#define ASM_TCP_C(...) #__VA_ARGS__ "\n"
static int lower_tcp_prelude(Assembler *a) {
  static const char *const parts[] = {
    "#if defined(__ZIRAN__) || defined(ZIRAN_STDLIB_H)\n",
    ASM_TCP_C(
      static int udp_send(int handle, unsigned address, unsigned port, unsigned char *data, unsigned n) {
        zx_value reply;
        int error = file_request(zxv_record("file", zxv_string("stream:udp:sendto"),
                                  "handle", zxv_number(handle), "address", zxv_number((double)address),
                                  "port", zxv_number(port), "data", zxv_bytes_from(data, n)), &reply);
        if (error) return error;
        return zxv_is_number(reply) && zxv_as_number(reply) == n ? (int)n : -EIO;
      }
      static int tcp_request(int handle, unsigned nr, unsigned address, unsigned port) {
        zx_value reply;
        const char *op = nr == 42 ? "stream:tcp:connect" : nr == 54 ? "stream:tcp:nodelay" :
                         nr == 3 ? "stream:tcp:getfl" : "stream:tcp:setfl";
        int error = file_request(zxv_record("file", zxv_string(op), "handle", zxv_number(handle),
                                            "address", zxv_number((double)address), "port", zxv_number(port),
                                            "enabled", zxv_number(address != 0)), &reply);
        if (error) return error;
        if (!zxv_is_number(reply)) return -EIO;
        double result = zxv_as_number(reply);
        if (result == 0) return 0;
        return nr == 3 && result == 1 ? 1 : -EIO;
      }
    ),
    "#else\n#include <arpa/inet.h>\n#include <netinet/tcp.h>\n#include <sys/socket.h>\n",
    ASM_TCP_C(
      static int udp_send(int fd, unsigned address, unsigned port, unsigned char *data, unsigned n) {
        struct sockaddr_in peer = {0};
        peer.sin_family = AF_INET;
        peer.sin_addr.s_addr = htonl(address);
        peer.sin_port = htons((unsigned short)port);
        ssize_t sent = sendto(fd, data, n, 0, (struct sockaddr *)&peer, sizeof peer);
        return sent < 0 ? -errno : (int)sent;
      }
      static int tcp_request(int fd, unsigned nr, unsigned address, unsigned port) {
        if (nr == 42) {
          struct sockaddr_in peer = {0};
          peer.sin_family = AF_INET;
          peer.sin_addr.s_addr = htonl(address);
          peer.sin_port = htons((unsigned short)port);
          return connect(fd, (struct sockaddr *)&peer, sizeof peer) ? -errno : 0;
        }
        if (nr == 54) {
          int enabled = address != 0;
          return setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &enabled, sizeof enabled) ? -errno : 0;
        }
        int flags = fcntl(fd, F_GETFL);
        if (flags < 0) return -errno;
        if (nr == 3) return !!(flags & O_NONBLOCK);
        return fcntl(fd, F_SETFL, address ? flags | O_NONBLOCK : flags & ~O_NONBLOCK) ? -errno : 0;
      }
    ),
    "#endif\n",
    ASM_TCP_C(
      static int ipv4_endpoint(FileWord *st, FileWord p, FileWord n, unsigned *ip, unsigned *port) {
        if (n != 16) return -EINVAL;
        if (!io_span(p, 16, 0)) return -EFAULT;
        if (mem_access(st, p, 2, 0, 0) != 2) return -EAFNOSUPPORT;
        *port = (unsigned)mem_access(st, p + 2, 1, 0, 0) * 256 +
                (unsigned)mem_access(st, p + 3, 1, 0, 0);
        if (!*port) return -EINVAL;
        unsigned address = 0;
        for (unsigned i = 4; i < 8; ++i)
          address = address * 256 + (unsigned)mem_access(st, p + i, 1, 0, 0);
        *ip = address;
        return 0;
      }
      static int guest_udp(FileWord *st, int handle, int sending, FileWord p, FileWord n,
                           FileWord flags, FileWord peer, FileWord size) {
        if (flags || (!sending && (peer || size))) return -ENOSYS;
        unsigned address = 0, port = 0;
        if (sending) {
          int error = ipv4_endpoint(st, peer, size, &address, &port);
          if (error) return error;
          if (n > 65507) return -90; /* EMSGSIZE: IPv4 minus IP and UDP headers */
        }
        if (n && (n > 4294967295ULL || !io_span(p, (unsigned)n, !sending))) return -EFAULT;
        unsigned count = n > 65507 ? 65507 : (unsigned)n;
        unsigned char *buf = malloc(count ? count : 1);
        if (!buf) return -ENOMEM;
        int len;
        if (sending) {
          for (unsigned i = 0; i < count; ++i)
            buf[i] = (unsigned char)mem_access(st, p+i, 1, 0, 0);
          len = udp_send(handle, address, port, buf, count);
        } else {
          len = stream_io(handle, buf, count, 0);
          if (len > (int)count) len = -EIO;
          for (int i = 0; i < len; ++i) mem_access(st, p+i, 1, 1, buf[i]);
        }
        free(buf);
        return len;
      }
    ),
    ASM_TCP_C(
      static FileWord guest_tcp(FileWord *st, unsigned nr, FileWord a, FileWord b,
                                FileWord c, FileWord d, FileWord e, FileWord f) {
        if (nr == 41) {
          if (a != 2) return -97; /* EAFNOSUPPORT */
          int udp = b == 2 || b == 2050;
          if (!udp && b != 1 && b != 2049) return -EINVAL;
          if (c && c != (udp ? 17 : 6)) return -EPROTONOSUPPORT;
          int slot = guest_free_slot();
          if (slot < 0) return -EMFILE;
          int handle = stream_open(2, !!(b & 2048), udp);
          if (handle < 0) return handle;
          guest_kind[slot] = udp ? GUEST_UDP : GUEST_TCP;
          guest_handle[slot] = handle;
          return slot + 3;
        }
        int slot = guest_slot(a);
        if (slot < 0) return -EBADF;
        if (nr == 44 || nr == 45) {
          if (guest_kind[slot] != GUEST_UDP) return -ENOTSOCK;
          return guest_udp(st, guest_handle[slot], nr == 44, b, c, d, e, f);
        }
        if (guest_kind[slot] != GUEST_TCP) return -88; /* ENOTSOCK */
        int handle = guest_handle[slot];
        if (nr == 42) {
          unsigned address, port;
          int error = ipv4_endpoint(st, b, c, &address, &port);
          if (error) return error;
          return tcp_request(handle, 42, address, port);
        }
        if (nr == 54) {
          if (b != 6 || c != 1) return -92; /* ENOPROTOOPT */
          if (e != 4) return -EINVAL;
          if (!io_span(d, 4, 0)) return -EFAULT;
          return tcp_request(handle, 54, mem_access(st, d, 4, 0, 0) != 0, 0);
        }
        if (nr == 72) {
          if (b == 3) {
            int enabled = tcp_request(handle, 3, 0, 0);
            if (enabled < 0) return enabled;
            return enabled ? 2050 : 2; /* O_RDWR | optional O_NONBLOCK */
          }
          if (b != 4 || (c & ~2050ULL)) return -EINVAL;
          return tcp_request(handle, 4, (c & 2048) != 0, 0);
        }
        return -ENOSYS;
      }
    )};
  for (size_t i = 0; i < sizeof parts / sizeof *parts; ++i) {
    if (!gas_append(&a->portable->code, parts[i], strlen(parts[i]))) {
      return as_fail(a, "portable TCP helpers exceed output limit");
    }
  }
  return 1;
}
#undef ASM_TCP_C
#endif
