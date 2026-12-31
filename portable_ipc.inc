/* Private AF_UNIX pairs. The kernel transports bytes and supplies poll/EOF.
 * SCM_RIGHTS is local to the guest: retain the open memory file at the
 * packet number or stream byte range, never serialize a host descriptor. */
#define ASM_IPC_C(...) #__VA_ARGS__ "\n"
static int lower_ipc_prelude(Assembler *a) {
  static const char *const parts[] = {
    "#if defined(__ZIRAN__) || defined(ZIRAN_STDLIB_H)\n",
    ASM_IPC_C(
      static int ipc_open(int *handles, unsigned type) {
        zx_value result;
        int e = file_request(zxv_record("file", zxv_string("stream:pair"),
                             "type", zxv_number(type & 15), "nonblock", zxv_number(!!(type & 2048))), &result);
        if (e) return e;
        for (int i = 0; i < 2; ++i) {
          zx_value h = zxv_get(result, zxv_number(i));
          if (!zxv_is_number(h)) return -EIO;
          handles[i] = (int)zxv_as_number(h);
          if (handles[i] < 0 || handles[i] >= 64) return -EIO;
        }
        return 0;
      }
      static int ipc_io(int handle, int sending, unsigned char *data, unsigned n, unsigned *flags, int attached) {
        zx_value value;
        zx_value request = zxv_record("file", zxv_string(sending ? "stream:sendmsg" : "stream:recvmsg"),
                    "handle", zxv_number(handle), "flags", zxv_number(*flags & 64),
                    "length", zxv_number(n), "data", zxv_bytes_from(data, sending ? n : 0));
        if (attached >= 0) zxv_set(request, zxv_string("memory"), zxv_number(attached));
        int e = file_request(request, &value);
        if (e) return e;
        if (sending) return zxv_is_number(value) ? (int)zxv_as_number(value) : -EIO;
        if (!zxv_is_bytes(value) || !zxv_length(value) || zxv_length(value) > n+1) return -EIO;
        unsigned len = (unsigned)zxv_length(value)-1;
        char *bytes = zxv_utf8(value);
        if (!bytes) return -ENOMEM;
        *flags = (unsigned char)bytes[0];
        memcpy(data, bytes+1, len);
        free(bytes);
        return (int)len;
      }
    ),
    "#else\n#include <sys/uio.h>\n",
    ASM_IPC_C(
      static int ipc_open(int *handles, unsigned type) {
        return socketpair(AF_UNIX, type | SOCK_CLOEXEC, 0, handles) ? -errno : 0;
      }
      static int ipc_io(int handle, int sending, unsigned char *data, unsigned n, unsigned *flags, int attached) {
        struct iovec vec = {data, n};
        struct msghdr msg = {0};
        msg.msg_iov = &vec;
        msg.msg_iovlen = 1;
        union { struct cmsghdr align; unsigned char bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
        if (attached >= 0) {
          if (!n) return -EINVAL;
          msg.msg_control = control.bytes;
          msg.msg_controllen = sizeof control.bytes;
          struct cmsghdr *header = CMSG_FIRSTHDR(&msg);
          header->cmsg_level = SOL_SOCKET;
          header->cmsg_type = SCM_RIGHTS;
          header->cmsg_len = CMSG_LEN(sizeof(int));
          memcpy(CMSG_DATA(header), &attached, sizeof attached);
        }
        int options = *flags & MSG_DONTWAIT;
        ssize_t len = sending ? sendmsg(handle, &msg, options | MSG_NOSIGNAL) : recvmsg(handle, &msg, options);
        *flags = msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC);
        return len < 0 ? -errno : (int)len;
      }
    ),
    "#endif\n",
    ASM_IPC_C(
      enum { GUEST_PAIR = 5, IPC_MAX = 131072, IPC_SHARED = -2 };
      typedef struct { int peer, packet; FileWord sent, received; } IpcEnd;
      typedef struct { MapFile *file; int to; FileWord start, end; } IpcRight;
      static IpcEnd ipc_end[64];
      static IpcRight ipc_right[64];
      static int guest_pair(FileWord *st, FileWord family, FileWord type, FileWord protocol, FileWord p) {
        if (family != 1) return -EAFNOSUPPORT;
        if ((type & ~526336ULL) != 5 && (type & ~526336ULL) != 1) return -EINVAL;
        if (protocol) return -EPROTONOSUPPORT;
        if (!io_span(p, 8, 1)) return -EFAULT;
        int slots[2], handles[2], count = 0;
        for (int i = 0; i < 64 && count < 2; ++i) if (!guest_kind[i]) slots[count++] = i;
        if (count != 2) return -EMFILE;
        int e = ipc_open(handles, (unsigned)type);
        if (e) return e;
        for (int i = 0; i < 2; ++i) {
          int s = slots[i];
          guest_kind[s] = GUEST_PAIR;
          guest_handle[s] = handles[i];
          ipc_end[s].peer = slots[1-i];
          ipc_end[s].packet = (type & 15) == 5;
          ipc_end[s].sent = ipc_end[s].received = 0;
          mem_access(st, p+4*i, 4, 1, s+3);
        }
        return 0;
      }
      static int ipc_close(int s) {
        int peer = ipc_end[s].peer;
        if (peer >= 0) ipc_end[peer].peer = -1;
        for (int i = 0; i < 64; ++i) {
          if (ipc_right[i].file && ipc_right[i].to == s) {
            map_file_drop(ipc_right[i].file);
            ipc_right[i].file = NULL;
          }
        }
        guest_kind[s] = 0;
        return stream_close(guest_handle[s]);
      }
      typedef struct {
        FileWord base[2], control, capacity;
        unsigned length[2], total, count;
        MapFile *file;
      } IpcMessage;
    ),
    /* Snapshot both vectors and validate every destination before dequeue. */
    ASM_IPC_C(
      static int ipc_decode(FileWord *st, FileWord p, int sending, IpcMessage *m) {
        if (!io_span(p, 56, 0) || (!sending && !io_span(p, 56, 1))) return -EFAULT;
        if (mem_access(st,p,8,0,0) || mem_access(st,p+8,4,0,0)) return -EINVAL;
        FileWord vec = mem_access(st,p+16,8,0,0), count = mem_access(st,p+24,8,0,0);
        if (count > 2) return -EMSGSIZE;
        m->count = (unsigned)count;
        if (count && !io_span(vec, 16*m->count, 0)) return -EFAULT;
        for (unsigned i = 0; i < m->count; ++i) {
          m->base[i] = mem_access(st,vec+16*i,8,0,0);
          FileWord len = mem_access(st,vec+16*i+8,8,0,0);
          if (len > IPC_MAX-m->total) return -EMSGSIZE;
          if (len && !io_span(m->base[i], (unsigned)len, !sending)) return -EFAULT;
          m->length[i] = (unsigned)len;
          m->total += (unsigned)len;
        }
        FileWord c = mem_access(st,p+32,8,0,0), cap = mem_access(st,p+40,8,0,0);
        m->control = c;
        m->capacity = cap;
        if (!cap) return 0;
        if (cap > IPC_MAX || !io_span(c,(unsigned)cap,!sending)) return -EFAULT;
        if (!sending) return 0;
        if (cap < 20 || cap > 24 || mem_access(st,c,8,0,0) != 20 ||
            mem_access(st,c+8,4,0,0) != 1 || mem_access(st,c+12,4,0,0) != 1) return -EINVAL;
        int slot = guest_slot(mem_access(st,c+16,4,0,0));
        if (slot < 0 || !shared_fd[slot]) return -EBADF;
        m->file = shared_fd[slot];
        return 0;
      }
      static void ipc_copy(FileWord *st, IpcMessage *m, unsigned char *data, unsigned len, int store) {
        unsigned k = 0;
        for (unsigned i = 0; i < m->count; ++i) {
          for (unsigned j = 0; j < m->length[i] && k < len; ++j, ++k) {
            if (store) mem_access(st,m->base[i]+j,1,1,data[k]);
            else data[k] = (unsigned char)mem_access(st,m->base[i]+j,1,0,0);
          }
        }
      }
    ),
    ASM_IPC_C(
      static void ipc_deliver(FileWord *st, FileWord p, IpcMessage *m, MapFile *file, unsigned flags) {
        unsigned used = 0;
        if (file) {
          int slot = guest_free_slot();
          if (slot < 0 || m->capacity < 20) {
            map_file_drop(file);
            flags |= 8;
          } else {
            guest_kind[slot] = GUEST_FILE;
            guest_handle[slot] = file->fd;
            file_flags[slot] = 2;
            mapped_file[slot] = file;
            shared_fd[slot] = file;
            FileWord c = m->control;
            mem_access(st,c,8,1,20);
            mem_access(st,c+8,4,1,1);
            mem_access(st,c+12,4,1,1);
            mem_access(st,c+16,4,1,slot+3);
            used = m->capacity < 24 ? (unsigned)m->capacity : 24;
          }
        }
        if (p) {
          mem_access(st,p+8,4,1,0);
          mem_access(st,p+40,8,1,used);
          mem_access(st,p+48,4,1,flags);
        }
      }
      static int ipc_transfer(FileWord *st, int s, FileWord msg, IpcMessage *m, int sending, unsigned flags) {
        IpcEnd *end = &ipc_end[s];
        IpcRight *right = NULL;
        unsigned n = m->total;
        for (unsigned i = 0; i < 64; ++i) {
          IpcRight *r = &ipc_right[i];
          if (sending) {
            if (m->file && !r->file) { right = r; break; }
          } else if (r->file && r->to == s && (!right || r->start < right->start)) right = r;
        }
        if (sending && m->file && !right) return -EAGAIN;
        if (sending && end->peer == -1) return -EPIPE;
        if (sending && m->file && end->peer == IPC_SHARED) return -EOPNOTSUPP;
        if (!sending && !end->packet && right && right->end - end->received < n)
          n = (unsigned)(right->end - end->received);
        unsigned char *data = malloc(n ? n : 1);
        if (!data) return -ENOMEM;
        if (sending) ipc_copy(st,m,data,n,0);
        int len = ipc_io(guest_handle[s],sending,data,n,&flags,-1);
        if (len >= 0 && !sending) ipc_copy(st,m,data,(unsigned)len,1);
        free(data);
        if (len < 0) return len;
        if (sending) {
          if (end->peer == IPC_SHARED) return len;
          IpcEnd *peer = &ipc_end[end->peer];
          if (right && (len || end->packet)) {
            right->file = m->file;
            ++m->file->refs;
            right->to = end->peer;
            right->start = peer->sent;
            right->end = peer->sent + (end->packet ? 1 : len);
          }
          peer->sent += end->packet ? 1 : len;
        } else {
          end->received += end->packet && end->received < end->sent ? 1 : len;
          MapFile *file = NULL;
          if (right && right->start < end->received) {
            file = right->file;
            right->file = NULL;
          }
          ipc_deliver(st,msg,m,file,flags);
        }
        return len;
      }
    ),
    ASM_IPC_C(
      static int guest_message(FileWord *st, unsigned nr, int s, FileWord p, FileWord n) {
        if (s < 0) return -EBADF;
        if (guest_kind[s] != GUEST_PAIR && guest_kind[s] != GUEST_UNIX) return -ENOTSOCK;
        if (nr == 3) return ipc_close(s);
        IpcMessage m;
        memset(&m,0,sizeof m);
        if (nr <= 1) {
          if (!n) return 0;
          if (n > IPC_MAX) return -EMSGSIZE;
          if (!io_span(p,(unsigned)n,!nr)) return -EFAULT;
          m.count = 1;
          m.base[0] = p;
          m.total = m.length[0] = (unsigned)n;
          return ipc_transfer(st,s,0,&m,nr==1,0);
        }
        if (n & ~(nr == 46 ? 16448ULL : 64ULL)) return -EOPNOTSUPP;
        int e = ipc_decode(st,p,nr==46,&m);
        if (e) return e;
        if (guest_kind[s] == GUEST_PAIR) return ipc_transfer(st,s,p,&m,nr==46,(unsigned)n);
        unsigned flags = (unsigned)n;
        unsigned char *data = malloc(m.total ? m.total : 1);
        if (!data) return -ENOMEM;
        if (nr == 46) ipc_copy(st,&m,data,m.total,0);
        int len = ipc_io(guest_handle[s],nr==46,data,m.total,&flags,m.file ? m.file->fd : -1);
        if (len >= 0 && nr == 47) {
          ipc_copy(st,&m,data,(unsigned)len,1);
          ipc_deliver(st,p,&m,NULL,flags);
        }
        free(data);
        return len;
      }
    )};
  for (size_t i = 0; i < sizeof parts / sizeof *parts; ++i) {
    if (!gas_append(&a->portable->code, parts[i], strlen(parts[i])))
      return as_fail(a, "portable IPC helpers exceed output limit");
  }
  return 1;
}
#undef ASM_IPC_C
