#include <cmath>
#include <cstdint>
#include <cstring>
#include <math.h>
#include <stdint.h>

namespace musl {
#include "musl/__math_divzero.c"
#include "musl/__math_divzerof.c"
#include "musl/__math_invalid.c"
#include "musl/__math_invalidf.c"
#include "musl/__math_oflow.c"
#include "musl/__math_oflowf.c"
#include "musl/__math_uflow.c"
#include "musl/__math_uflowf.c"
#include "musl/__math_xflow.c"
#include "musl/__math_xflowf.c"

#include "musl/exp2f_data.c"
#undef N
#include "musl/exp_data.c"
#undef N
#include "musl/log2_data.c"
#undef N
#include "musl/log_data.c"
#undef N
#include "musl/logf_data.c"
#undef N
#include "musl/pow_data.c"
#undef N
#undef A
#include "musl/powf_data.c"
#undef N
}
