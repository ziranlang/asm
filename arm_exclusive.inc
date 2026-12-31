#ifndef ZIRAN_ARM_EXCLUSIVE_INCLUDED
#define ZIRAN_ARM_EXCLUSIVE_INCLUDED

/* One local reservation per invocation of the generated C program. Address
 * expressions refer to bounds-checked guest memory. A zero size means open.
 * Each byte-count string occurs once so emitters can use a format argument. */
#define ARM_MONITOR_DECL "unsigned long long arm_addr=0,arm_size=0;"
#define ARM_MONITOR_CLEAR "arm_size=0;"
#define ARM_MONITOR_SET(address, bytes) "arm_addr=(" address ");arm_size=(" bytes ");"
#define ARM_MONITOR_MATCH(address, bytes)                                              \
  "(arm_addr==(" address ")&&arm_size==(" bytes "))"
#define ARM_MONITOR_INVALIDATE(address, bytes)                                         \
  "if((" address ")<arm_addr+arm_size&&arm_addr<(" address ")+(" bytes                 \
  ")){" ARM_MONITOR_CLEAR "}"

#endif
