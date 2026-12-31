"""Compare Cortex-A15 VFPv4 and NEON fused operations with saved ZX."""
from arm32_vector import verify

CASES = {
    'clang_o0': ('vmov.f32 s0,#9.0; mov r1,#129; vmov s2,r1; vcvt.f32.u32 s2,s2; '
                 'vmov.f32 s4,#0.5; vfma.f32 s0,s2,s4; vcvt.u32.f32 s0,s0; vmov r0,s0'),
    # (1 + ulp) * (1 - ulp) - 1 is nonzero only with a fused product.
    'single_cancel': ('vmov.f32 s0,#-1.0; movw r1,#1; movt r1,#0x3f80; vmov s2,r1; '
                      'movw r1,#0xfffe; movt r1,#0x3f7f; vmov s4,r1; vfma.f32 s0,s2,s4; '
                      'vmov r0,s0; lsr r0,r0,#24'),
    'double_cancel': ('vmov.f64 d0,#-1.0; mov r1,#1; mov r2,#0; movt r2,#0x3ff0; '
                      'vmov d1,r1,r2; mvn r1,#1; mvn r2,#0; movt r2,#0x3fef; vmov d2,r1,r2; '
                      'vfma.f64 d0,d1,d2; vmov r1,r0,d0; lsr r0,r0,#24'),
    # The tiny negative addend moves a halfway product below the tie even
    # though the sum rounded to binary64 would still be the midpoint.
    'single_midpoint': ('mov r1,#1; movt r1,#0x3f80; vmov s1,r1; vmov.f32 s2,#1.5; '
                        'mov r1,#0; movt r1,#0x9f80; vmov s0,r1; vfma.f32 s0,s1,s2; vmov r0,s0'),
    'round_up': ('mov r1,#0x400000; vmsr fpscr,r1; vmov.f32 s0,#1.0; mov r1,#0; '
                 'movt r1,#0x3080; vmov s1,r1; vfma.f32 s0,s1,s1; vmov r0,s0; '
                 'vmrs r1,fpscr; eor r0,r0,r1'),
    'invalid_product': ('veor d0,d0,d0; mov r1,#0; movt r1,#0x7f80; vmov s2,r1; '
                        'vfma.f32 s0,s1,s2; vmrs r0,fpscr'),
    'packed_cancel': ('vmov.f32 q0,#-1.0; movw r1,#1; movt r1,#0x3f80; vdup.32 q1,r1; '
                      'movw r1,#0xfffe; movt r1,#0x3f7f; vdup.32 q2,r1; vfma.f32 q0,q1,q2; '
                      'vmov r0,s3; lsr r0,r0,#24'),
    'alias_left': ('vmov.f32 s3,#3.0; vmov.f32 s2,#5.0; vfma.f32 s3,s3,s2; '
                   'vadd.f32 s3,s3,s2; vcvt.s32.f32 s0,s3; vmov r0,s0'),
    'alias_right': ('vmov.f64 d17,#3.0; vmov.f64 d18,#5.0; vfms.f64 d17,d18,d17; '
                    'vcvt.s32.f64 s0,d17; vmov r0,s0'),
    'alias_all': ('vmov.f32 q0,#2.0; vmov.f32 s3,#4.0; vfma.f32 q0,q0,q0; '
                  'vcvt.s32.f32 q0,q0; vmov r0,s3'),
    'packed_sub': ('vmov.f32 d16,#7.0; vmov.f32 d17,#3.0; vfms.f32 d16,d17,d16; '
                   'vcvt.s32.f32 d16,d16; vmov.32 r0,d16[1]'),
    'neg_add': ('vmov.f32 s0,#3.0; vmov.f32 s1,#4.0; vfnma.f32 s0,s1,s1; '
                'vcvt.s32.f32 s0,s0; vmov r0,s0'),
    'neg_sub': ('vmov.f64 d0,#3.0; vmov.f64 d1,#4.0; vfnms.f64 d0,d1,d1; '
                'vcvt.s32.f64 s0,d0; vmov r0,s0'),
}

INVALID = ('vfma.f32 s0,d1,s2', 'vfms.i32 q0,q1,q2', 'vfma.f64 q0,q1,q2',
           'vfma.f32 s0,s1', 'vfnma.f32 d0,d1,d2', 'vfnms.f32 q0,q1,q2',
           'vfma.f64 s0,s1,s2', 'vfms.f32 s32,s1,s2', 'vfma s0,s1,s2')

if __name__ == '__main__':
    verify(CASES, INVALID, 'neon-vfpv4')
