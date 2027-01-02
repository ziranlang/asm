/* KNC MVEX. Reuse the shared ModRM/SIB and compressed displacement writers.
 * Fields follow Iced 1.21 OpCodeInfo. pp includes W in bit 7. Tuple is in bytes.
 * Undocumented instructions need the prefix/map/W/opcode to identify them. */
enum {
  M_SRC = 1,
  M_KSRC = 2,
  M_KDST = 4,
  M_STORE = 8,
  M_MEMORY = 16,
  M_IMM = 32,
  M_SHIFT = 64,
  M_HINT = 128,
  M_VSIB = 256,
  M_MASK = 512,
  M_EH = 1024,
  M_SHARED = 2048,
  M_EQ = 4096
};

typedef struct {
  const char *name;
  unsigned char map, pp, opcode, tuple, group;
  unsigned flags;
} MvexForm;

static const MvexForm mvex_forms[] = {
    {"vprefetchnta", 1, 0x00, 0x18, 64, 0, M_MEMORY | M_HINT},
    {"vprefetch0", 1, 0x00, 0x18, 64, 1, M_MEMORY | M_HINT},
    {"vprefetch1", 1, 0x00, 0x18, 64, 2, M_MEMORY | M_HINT},
    {"vprefetch2", 1, 0x00, 0x18, 64, 3, M_MEMORY | M_HINT},
    {"vprefetchenta", 1, 0x00, 0x18, 64, 4, M_MEMORY | M_HINT},
    {"vprefetche0", 1, 0x00, 0x18, 64, 5, M_MEMORY | M_HINT},
    {"vprefetche1", 1, 0x00, 0x18, 64, 6, M_MEMORY | M_HINT},
    {"vprefetche2", 1, 0x00, 0x18, 64, 7, M_MEMORY | M_HINT},
    {"vmovaps", 1, 0x00, 0x28, 64, 0, M_SHARED},
    {"vmovapd", 1, 0x81, 0x28, 64, 0, M_SHARED},
    {"vmovaps", 1, 0x00, 0x29, 64, 0, M_STORE | M_MEMORY | M_SHARED},
    {"vmovapd", 1, 0x81, 0x29, 64, 0, M_STORE | M_MEMORY | M_SHARED},
    {"vmovnrapd", 1, 0x82, 0x29, 64, 0, M_STORE | M_MEMORY},
    {"vmovnrngoapd", 1, 0x82, 0x29, 64, 0, M_STORE | M_MEMORY | M_EH},
    {"vmovnraps", 1, 0x03, 0x29, 64, 0, M_STORE | M_MEMORY},
    {"vmovnrngoaps", 1, 0x03, 0x29, 64, 0, M_STORE | M_MEMORY | M_EH},
    {"vaddps", 1, 0x00, 0x58, 64, 0, M_SRC | M_SHARED},
    {"vaddpd", 1, 0x81, 0x58, 64, 0, M_SRC | M_SHARED},
    {"vmulps", 1, 0x00, 0x59, 64, 0, M_SRC | M_SHARED},
    {"vmulpd", 1, 0x81, 0x59, 64, 0, M_SRC | M_SHARED},
    {"vcvtps2pd", 1, 0x00, 0x5a, 32, 0, M_SHARED},
    {"vcvtpd2ps", 1, 0x81, 0x5a, 64, 0, M_SHARED},
    {"vsubps", 1, 0x00, 0x5c, 64, 0, M_SRC | M_SHARED},
    {"vsubpd", 1, 0x81, 0x5c, 64, 0, M_SRC | M_SHARED},
    {"vpcmpgtd", 1, 0x01, 0x66, 64, 0, M_KDST | M_SRC | M_SHARED},
    {"vmovdqa32", 1, 0x01, 0x6f, 64, 0, M_SHARED},
    {"vmovdqa64", 1, 0x81, 0x6f, 64, 0, M_SHARED},
    {"vpshufd", 1, 0x01, 0x70, 64, 0, M_IMM | M_SHARED},
    {"vpsrld", 1, 0x01, 0x72, 64, 2, M_IMM | M_SHIFT | M_SHARED},
    {"vpsrad", 1, 0x01, 0x72, 64, 4, M_IMM | M_SHIFT | M_SHARED},
    {"vpslld", 1, 0x01, 0x72, 64, 6, M_IMM | M_SHIFT | M_SHARED},
    {"vpcmpeqd", 1, 0x01, 0x76, 64, 0, M_KDST | M_SRC | M_SHARED},
    {"vcvtudq2pd", 1, 0x02, 0x7a, 32, 0, M_SHARED},
    {"vmovdqa32", 1, 0x01, 0x7f, 64, 0, M_STORE | M_MEMORY | M_SHARED},
    {"vmovdqa64", 1, 0x81, 0x7f, 64, 0, M_STORE | M_MEMORY | M_SHARED},
    {"clevict1", 1, 0x02, 0xae, 64, 7, M_MEMORY | M_HINT},
    {"clevict0", 1, 0x03, 0xae, 64, 7, M_MEMORY | M_HINT},
    {"vcmpps", 1, 0x00, 0xc2, 64, 0, M_KDST | M_SRC | M_IMM | M_SHARED},
    {"vcmpeqps", 1, 0x00, 0xc2, 64, 0, M_KDST | M_SRC | M_SHARED | M_EQ},
    {"vcmppd", 1, 0x81, 0xc2, 64, 0, M_KDST | M_SRC | M_IMM | M_SHARED},
    {"vcmpeqpd", 1, 0x81, 0xc2, 64, 0, M_KDST | M_SRC | M_SHARED | M_EQ},
    {"vpandd", 1, 0x01, 0xdb, 64, 0, M_SRC | M_SHARED},
    {"vpandq", 1, 0x81, 0xdb, 64, 0, M_SRC | M_SHARED},
    {"vpandnd", 1, 0x01, 0xdf, 64, 0, M_SRC | M_SHARED},
    {"vpandnq", 1, 0x81, 0xdf, 64, 0, M_SRC | M_SHARED},
    {"vcvtdq2pd", 1, 0x02, 0xe6, 32, 0, M_SHARED},
    {"vpord", 1, 0x01, 0xeb, 64, 0, M_SRC | M_SHARED},
    {"vporq", 1, 0x81, 0xeb, 64, 0, M_SRC | M_SHARED},
    {"vpxord", 1, 0x01, 0xef, 64, 0, M_SRC | M_SHARED},
    {"vpxorq", 1, 0x81, 0xef, 64, 0, M_SRC | M_SHARED},
    {"vpsubd", 1, 0x01, 0xfa, 64, 0, M_SRC | M_SHARED},
    {"vpaddd", 1, 0x01, 0xfe, 64, 0, M_SRC | M_SHARED},
    {"vbroadcastss", 2, 0x01, 0x18, 4, 0, M_MEMORY | M_SHARED},
    {"vbroadcastsd", 2, 0x81, 0x19, 8, 0, M_MEMORY | M_SHARED},
    {"vbroadcastf32x4", 2, 0x01, 0x1a, 16, 0, M_MEMORY | M_SHARED},
    {"vbroadcastf64x4", 2, 0x81, 0x1b, 32, 0, M_MEMORY | M_SHARED},
    {"vptestmd", 2, 0x01, 0x27, 64, 0, M_KDST | M_SRC | M_SHARED},
    {"vpermd", 2, 0x01, 0x36, 64, 0, M_SRC | M_SHARED},
    {"vpminsd", 2, 0x01, 0x39, 64, 0, M_SRC | M_SHARED},
    {"vpminud", 2, 0x01, 0x3b, 64, 0, M_SRC | M_SHARED},
    {"vpmaxsd", 2, 0x01, 0x3d, 64, 0, M_SRC | M_SHARED},
    {"vpmaxud", 2, 0x01, 0x3f, 64, 0, M_SRC | M_SHARED},
    {"vpmulld", 2, 0x01, 0x40, 64, 0, M_SRC | M_SHARED},
    {"vgetexpps", 2, 0x01, 0x42, 64, 0, M_SHARED},
    {"vgetexppd", 2, 0x81, 0x42, 64, 0, M_SHARED},
    {"vpsrlvd", 2, 0x01, 0x45, 64, 0, M_SRC | M_SHARED},
    {"vpsravd", 2, 0x01, 0x46, 64, 0, M_SRC | M_SHARED},
    {"vpsllvd", 2, 0x01, 0x47, 64, 0, M_SRC | M_SHARED},
    {"vundoc_66_0f38_w0_48", 2, 0x01, 0x48, 64, 0, 0},
    {"vundoc_66_0f38_w0_49", 2, 0x01, 0x49, 64, 0, 0},
    {"vundoc_66_0f38_w0_4a", 2, 0x01, 0x4a, 64, 0, 0},
    {"vundoc_66_0f38_w0_4b", 2, 0x01, 0x4b, 64, 0, 0},
    {"vaddnps", 2, 0x01, 0x50, 64, 0, M_SRC},
    {"vaddnpd", 2, 0x81, 0x50, 64, 0, M_SRC},
    {"vgmaxabsps", 2, 0x01, 0x51, 64, 0, M_SRC},
    {"vgminps", 2, 0x01, 0x52, 64, 0, M_SRC},
    {"vgminpd", 2, 0x81, 0x52, 64, 0, M_SRC},
    {"vgmaxps", 2, 0x01, 0x53, 64, 0, M_SRC},
    {"vgmaxpd", 2, 0x81, 0x53, 64, 0, M_SRC},
    {"vundoc_66_0f38_w0_54", 2, 0x01, 0x54, 64, 0, M_SRC},
    {"vfixupnanps", 2, 0x01, 0x55, 64, 0, M_SRC},
    {"vfixupnanpd", 2, 0x81, 0x55, 64, 0, M_SRC},
    {"vundoc_66_0f38_w0_56", 2, 0x01, 0x56, 64, 0, M_SRC},
    {"vundoc_66_0f38_w0_57", 2, 0x01, 0x57, 64, 0, M_SRC},
    {"vpbroadcastd", 2, 0x01, 0x58, 4, 0, M_MEMORY | M_SHARED},
    {"vpbroadcastq", 2, 0x81, 0x59, 8, 0, M_MEMORY | M_SHARED},
    {"vbroadcasti32x4", 2, 0x01, 0x5a, 16, 0, M_MEMORY | M_SHARED},
    {"vbroadcasti64x4", 2, 0x81, 0x5b, 32, 0, M_MEMORY | M_SHARED},
    {"vpadcd", 2, 0x01, 0x5c, 64, 0, M_KSRC},
    {"vpaddsetcd", 2, 0x01, 0x5d, 64, 0, M_KSRC},
    {"vpsbbd", 2, 0x01, 0x5e, 64, 0, M_KSRC},
    {"vpsubsetbd", 2, 0x01, 0x5f, 64, 0, M_KSRC},
    {"vpblendmd", 2, 0x01, 0x64, 64, 0, M_SRC | M_SHARED},
    {"vpblendmq", 2, 0x81, 0x64, 64, 0, M_SRC | M_SHARED},
    {"vblendmps", 2, 0x01, 0x65, 64, 0, M_SRC | M_SHARED},
    {"vblendmpd", 2, 0x81, 0x65, 64, 0, M_SRC | M_SHARED},
    {"vundoc_66_0f38_w0_67", 2, 0x01, 0x67, 64, 0, M_SRC},
    {"vundoc_66_0f38_w0_68", 2, 0x01, 0x68, 64, 0, 0},
    {"vundoc_66_0f38_w0_69", 2, 0x01, 0x69, 64, 0, 0},
    {"vundoc_66_0f38_w0_6a", 2, 0x01, 0x6a, 64, 0, 0},
    {"vundoc_66_0f38_w0_6b", 2, 0x01, 0x6b, 64, 0, 0},
    {"vpsubrd", 2, 0x01, 0x6c, 64, 0, M_SRC},
    {"vsubrps", 2, 0x01, 0x6d, 64, 0, M_SRC},
    {"vsubrpd", 2, 0x81, 0x6d, 64, 0, M_SRC},
    {"vpsbbrd", 2, 0x01, 0x6e, 64, 0, M_KSRC},
    {"vpsubrsetbd", 2, 0x01, 0x6f, 64, 0, M_KSRC},
    {"vundoc_66_0f38_w0_70", 2, 0x01, 0x70, 64, 0, M_SRC},
    {"vundoc_66_0f38_w0_71", 2, 0x01, 0x71, 64, 0, M_SRC},
    {"vundoc_66_0f38_w0_72", 2, 0x01, 0x72, 64, 0, M_SRC},
    {"vundoc_66_0f38_w0_73", 2, 0x01, 0x73, 64, 0, M_SRC},
    {"vpcmpltd", 2, 0x01, 0x74, 64, 0, M_KDST | M_SRC | M_SHARED},
    {"vscaleps", 2, 0x01, 0x84, 64, 0, M_SRC},
    {"vpmulhud", 2, 0x01, 0x86, 64, 0, M_SRC},
    {"vpmulhd", 2, 0x01, 0x87, 64, 0, M_SRC},
    {"vpgatherdd", 2, 0x01, 0x90, 4, 0, M_MEMORY | M_VSIB | M_MASK | M_SHARED},
    {"vpgatherdq", 2, 0x81, 0x90, 8, 0, M_MEMORY | M_VSIB | M_MASK | M_SHARED},
    {"vgatherdps", 2, 0x01, 0x92, 4, 0, M_MEMORY | M_VSIB | M_MASK | M_SHARED},
    {"vgatherdpd", 2, 0x81, 0x92, 8, 0, M_MEMORY | M_VSIB | M_MASK | M_SHARED},
    {"vundoc_66_0f38_w0_94", 2, 0x01, 0x94, 64, 0, M_SRC},
    {"vundoc_66_0f38_w1_94", 2, 0x81, 0x94, 64, 0, M_SRC},
    {"vfmadd132ps", 2, 0x01, 0x98, 64, 0, M_SRC | M_SHARED},
    {"vfmadd132pd", 2, 0x81, 0x98, 64, 0, M_SRC | M_SHARED},
    {"vfmsub132ps", 2, 0x01, 0x9a, 64, 0, M_SRC | M_SHARED},
    {"vfmsub132pd", 2, 0x81, 0x9a, 64, 0, M_SRC | M_SHARED},
    {"vfnmadd132ps", 2, 0x01, 0x9c, 64, 0, M_SRC | M_SHARED},
    {"vfnmadd132pd", 2, 0x81, 0x9c, 64, 0, M_SRC | M_SHARED},
    {"vfnmsub132ps", 2, 0x01, 0x9e, 64, 0, M_SRC | M_SHARED},
    {"vfnmsub132pd", 2, 0x81, 0x9e, 64, 0, M_SRC | M_SHARED},
    {"vpscatterdd", 2, 0x01, 0xa0, 4, 0,
     M_STORE | M_MEMORY | M_VSIB | M_MASK | M_SHARED},
    {"vpscatterdq", 2, 0x81, 0xa0, 8, 0,
     M_STORE | M_MEMORY | M_VSIB | M_MASK | M_SHARED},
    {"vscatterdps", 2, 0x01, 0xa2, 4, 0,
     M_STORE | M_MEMORY | M_VSIB | M_MASK | M_SHARED},
    {"vscatterdpd", 2, 0x81, 0xa2, 8, 0,
     M_STORE | M_MEMORY | M_VSIB | M_MASK | M_SHARED},
    {"vfmadd233ps", 2, 0x01, 0xa4, 64, 0, M_SRC},
    {"vfmadd213ps", 2, 0x01, 0xa8, 64, 0, M_SRC | M_SHARED},
    {"vfmadd213pd", 2, 0x81, 0xa8, 64, 0, M_SRC | M_SHARED},
    {"vfmsub213ps", 2, 0x01, 0xaa, 64, 0, M_SRC | M_SHARED},
    {"vfmsub213pd", 2, 0x81, 0xaa, 64, 0, M_SRC | M_SHARED},
    {"vfnmadd213ps", 2, 0x01, 0xac, 64, 0, M_SRC | M_SHARED},
    {"vfnmadd213pd", 2, 0x81, 0xac, 64, 0, M_SRC | M_SHARED},
    {"vfnmsub213ps", 2, 0x01, 0xae, 64, 0, M_SRC | M_SHARED},
    {"vfnmsub213pd", 2, 0x81, 0xae, 64, 0, M_SRC | M_SHARED},
    {"vundoc_66_0f38_w0_b0", 2, 0x01, 0xb0, 4, 0, M_MEMORY | M_VSIB | M_MASK},
    {"vundoc_66_0f38_w0_b2", 2, 0x01, 0xb2, 4, 0, M_MEMORY | M_VSIB | M_MASK},
    {"vpmadd233d", 2, 0x01, 0xb4, 64, 0, M_SRC},
    {"vpmadd231d", 2, 0x01, 0xb5, 64, 0, M_SRC},
    {"vfmadd231ps", 2, 0x01, 0xb8, 64, 0, M_SRC | M_SHARED},
    {"vfmadd231pd", 2, 0x81, 0xb8, 64, 0, M_SRC | M_SHARED},
    {"vfmsub231ps", 2, 0x01, 0xba, 64, 0, M_SRC | M_SHARED},
    {"vfmsub231pd", 2, 0x81, 0xba, 64, 0, M_SRC | M_SHARED},
    {"vfnmadd231ps", 2, 0x01, 0xbc, 64, 0, M_SRC | M_SHARED},
    {"vfnmadd231pd", 2, 0x81, 0xbc, 64, 0, M_SRC | M_SHARED},
    {"vfnmsub231ps", 2, 0x01, 0xbe, 64, 0, M_SRC | M_SHARED},
    {"vfnmsub231pd", 2, 0x81, 0xbe, 64, 0, M_SRC | M_SHARED},
    {"vundoc_66_0f38_w0_c0", 2, 0x01, 0xc0, 4, 0, M_MEMORY | M_VSIB | M_MASK},
    {"vgatherpf0hintdps", 2, 0x01, 0xc6, 4, 0, M_MEMORY | M_HINT | M_VSIB | M_MASK},
    {"vgatherpf0hintdpd", 2, 0x81, 0xc6, 8, 0, M_MEMORY | M_HINT | M_VSIB | M_MASK},
    {"vgatherpf0dps", 2, 0x01, 0xc6, 4, 1,
     M_MEMORY | M_HINT | M_VSIB | M_MASK | M_SHARED},
    {"vgatherpf1dps", 2, 0x01, 0xc6, 4, 2,
     M_MEMORY | M_HINT | M_VSIB | M_MASK | M_SHARED},
    {"vscatterpf0hintdps", 2, 0x01, 0xc6, 4, 4, M_MEMORY | M_HINT | M_VSIB | M_MASK},
    {"vscatterpf0hintdpd", 2, 0x81, 0xc6, 8, 4, M_MEMORY | M_HINT | M_VSIB | M_MASK},
    {"vscatterpf0dps", 2, 0x01, 0xc6, 4, 5,
     M_MEMORY | M_HINT | M_VSIB | M_MASK | M_SHARED},
    {"vscatterpf1dps", 2, 0x01, 0xc6, 4, 6,
     M_MEMORY | M_HINT | M_VSIB | M_MASK | M_SHARED},
    {"vexp223ps", 2, 0x01, 0xc8, 64, 0, 0},
    {"vlog2ps", 2, 0x01, 0xc9, 64, 0, 0},
    {"vrcp23ps", 2, 0x01, 0xca, 64, 0, 0},
    {"vrsqrt23ps", 2, 0x01, 0xcb, 64, 0, 0},
    {"vaddsetsps", 2, 0x01, 0xcc, 64, 0, M_SRC | M_MASK},
    {"vpaddsetsd", 2, 0x01, 0xcd, 64, 0, M_SRC | M_MASK},
    {"vundoc_66_0f38_w0_ce", 2, 0x01, 0xce, 64, 0, M_SRC},
    {"vundoc_66_0f38_w1_ce", 2, 0x81, 0xce, 64, 0, M_SRC},
    {"vundoc_66_0f38_w0_cf", 2, 0x01, 0xcf, 64, 0, M_SRC},
    {"vloadunpackld", 2, 0x00, 0xd0, 4, 0, M_MEMORY},
    {"vloadunpacklq", 2, 0x80, 0xd0, 8, 0, M_MEMORY},
    {"vpackstoreld", 2, 0x01, 0xd0, 4, 0, M_STORE | M_MEMORY},
    {"vpackstorelq", 2, 0x81, 0xd0, 8, 0, M_STORE | M_MEMORY},
    {"vloadunpacklps", 2, 0x00, 0xd1, 4, 0, M_MEMORY},
    {"vloadunpacklpd", 2, 0x80, 0xd1, 8, 0, M_MEMORY},
    {"vpackstorelps", 2, 0x01, 0xd1, 4, 0, M_STORE | M_MEMORY},
    {"vpackstorelpd", 2, 0x81, 0xd1, 8, 0, M_STORE | M_MEMORY},
    {"vundoc_0f38_w0_d2", 2, 0x00, 0xd2, 64, 0, 0},
    {"vundoc_66_0f38_w0_d2", 2, 0x01, 0xd2, 64, 0, 0},
    {"vundoc_0f38_w0_d3", 2, 0x00, 0xd3, 64, 0, 0},
    {"vloadunpackhd", 2, 0x00, 0xd4, 4, 0, M_MEMORY},
    {"vloadunpackhq", 2, 0x80, 0xd4, 8, 0, M_MEMORY},
    {"vpackstorehd", 2, 0x01, 0xd4, 4, 0, M_STORE | M_MEMORY},
    {"vpackstorehq", 2, 0x81, 0xd4, 8, 0, M_STORE | M_MEMORY},
    {"vloadunpackhps", 2, 0x00, 0xd5, 4, 0, M_MEMORY},
    {"vloadunpackhpd", 2, 0x80, 0xd5, 8, 0, M_MEMORY},
    {"vpackstorehps", 2, 0x01, 0xd5, 4, 0, M_STORE | M_MEMORY},
    {"vpackstorehpd", 2, 0x81, 0xd5, 8, 0, M_STORE | M_MEMORY},
    {"vundoc_0f38_w0_d6", 2, 0x00, 0xd6, 64, 0, 0},
    {"vundoc_66_0f38_w0_d6", 2, 0x01, 0xd6, 64, 0, 0},
    {"vundoc_0f38_w0_d7", 2, 0x00, 0xd7, 64, 0, 0},
    {"valignd", 3, 0x01, 0x03, 64, 0, M_SRC | M_IMM | M_SHARED},
    {"vpermf32x4", 3, 0x01, 0x07, 64, 0, M_IMM},
    {"vpcmpud", 3, 0x01, 0x1e, 64, 0, M_KDST | M_SRC | M_IMM | M_SHARED},
    {"vpcmpequd", 3, 0x01, 0x1e, 64, 0, M_KDST | M_SRC | M_SHARED | M_EQ},
    {"vpcmpd", 3, 0x01, 0x1f, 64, 0, M_KDST | M_SRC | M_IMM | M_SHARED},
    {"vgetmantps", 3, 0x01, 0x26, 64, 0, M_IMM | M_SHARED},
    {"vgetmantpd", 3, 0x81, 0x26, 64, 0, M_IMM | M_SHARED},
    {"vrndfxpntps", 3, 0x01, 0x52, 64, 0, M_IMM},
    {"vrndfxpntpd", 3, 0x81, 0x52, 64, 0, M_IMM},
    {"vcvtfxpntudq2ps", 3, 0x00, 0xca, 64, 0, M_IMM},
    {"vcvtfxpntps2udq", 3, 0x01, 0xca, 64, 0, M_IMM},
    {"vcvtfxpntpd2udq", 3, 0x83, 0xca, 64, 0, M_IMM},
    {"vcvtfxpntdq2ps", 3, 0x00, 0xcb, 64, 0, M_IMM},
    {"vcvtfxpntps2dq", 3, 0x01, 0xcb, 64, 0, M_IMM},
    {"vundoc_66_0f3a_w0_d0", 3, 0x01, 0xd0, 64, 0, M_IMM},
    {"vundoc_66_0f3a_w0_d1", 3, 0x01, 0xd1, 64, 0, M_IMM},
    {"vcvtfxpntpd2dq", 3, 0x83, 0xe6, 64, 0, M_IMM},
};

static const MvexForm *mvex_find(const char *op, Operand d) {
  /* Only the two cache eviction hints lack the vector prefix. */
  if (d.evex == 1 || (*op != 'v' && strncmp(op, "clevict", 7))) {
    return NULL;
  }
  for (size_t i = 0; i < sizeof mvex_forms / sizeof *mvex_forms; ++i) {
    const MvexForm *f = mvex_forms + i;
    if ((f->flags & M_SHARED) && d.evex != 2) {
      continue;
    }
    if (!!(f->flags & (M_STORE | M_HINT)) == (d.kind == MEM) && !strcmp(op, f->name)) {
      return f;
    }
  }
  return NULL;
}

static int x86_mvex(X86Output *o, const MvexForm *f, Operand d, Operand s, Operand t,
                    Operand u) {
  unsigned flags = f->flags;
  Operand args[] = {d, s, t, u};
  if (o->mode != 64 || d.mask < 0 || d.mask > 7 || ((flags & M_MASK) && !d.mask) ||
      ((flags & M_HINT) && !(flags & M_VSIB) && d.mask)) {
    return 0;
  }
  for (int i = 0; i < 4; ++i) {
    if (args[i].zero || args[i].broadcast || (i && (args[i].mask || args[i].evex))) {
      return 0;
    }
  }
  Operand reg = d, rm = s;
  int v = 0, n = 2;
  if (flags & M_HINT) {
    reg.reg = f->group;
    rm = d;
    n = 1;
  } else if (flags & M_STORE) {
    reg = s;
    rm = d;
    if (!x86_vec(s, 512)) {
      return 0;
    }
  } else {
    if (flags & M_KDST ? d.kind != KREG : !x86_vec(d, 512)) {
      return 0;
    }
    if (flags & (M_SRC | M_KSRC)) {
      if (flags & M_KSRC ? s.kind != KREG : !x86_vec(s, 512)) {
        return 0;
      }
      v = s.reg;
      rm = t;
      n = 3;
    } else if (flags & M_SHIFT) {
      v = d.reg;
      reg.reg = f->group;
    }
  }
  Operand imm = {0};
  if (flags & M_IMM) {
    imm = args[n++];
  }
  if (flags & M_EQ) {
    imm.kind = IMM;
  }
  for (; n < 4; ++n) {
    if (args[n].kind != NONE) {
      return 0;
    }
  }
  int mem = rm.kind == MEM;
  if (mem ? !x86_mem(rm, f->tuple * 8) : ((flags & M_MEMORY) || !x86_vec(rm, 512))) {
    return 0;
  }
  if (flags & M_VSIB) {
    if (rm.index < 32 || rm.index >= 64) {
      return 0;
    }
    rm.index -= 32;
    if (!(flags & (M_HINT | M_STORE)) && rm.index == reg.reg) {
      return 0;
    }
    v = rm.index & 16;
  } else if (mem && rm.index >= 16) {
    return 0;
  }
  int x = mem ? rm.index >= 0 && (rm.index & 8) : !!(rm.reg & 16);
  int b = mem ? rm.base >= 8 && rm.base < 16 : !!(rm.reg & 8);
  int ext = ((reg.reg & 8) << 4) | (x << 6) | (b << 5) | (reg.reg & 16);
  o->bytes[o->n++] = 0x62;
  o->bytes[o->n++] = (0xf0 ^ ext) | f->map;
  o->bytes[o->n++] = f->pp | ((15 ^ (v & 15)) << 3);
  o->bytes[o->n++] = (flags & M_EH ? 128 : 0) | (v & 16 ? 0 : 8) | d.mask;
  o->bytes[o->n++] = f->opcode;
  return evex_address(o, reg, rm, f->tuple) &&
         (!(flags & (M_IMM | M_EQ)) || x86_immediate(o, imm, 1, 8));
}
