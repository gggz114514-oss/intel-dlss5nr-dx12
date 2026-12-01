// This is auto-generated SYCL integration header.

#include <sycl/detail/defines_elementary.hpp>
#include <sycl/detail/kernel_desc.hpp>
#include <sycl/ext/oneapi/experimental/free_function_traits.hpp>
#include <sycl/access/access.hpp>

#ifndef SYCL_LANGUAGE_VERSION
#define SYCL_LANGUAGE_VERSION 202012L
#endif //SYCL_LANGUAGE_VERSION

// Forward declarations of templated kernel function types:
class DeepSplitDown;
class DeepVitHead;
class DeepVitBlend;
template <int Rows> class SplitL0;
template <int Kind> class Dense;
class DeepSplitUnshift;
class DeepSplitShift;
template <int Kind, int Rows> class DenseN16;
template <bool L2Bypass> class VitQkv;
template <int Rows> class VitAttn;
namespace small { 
class UpsampleKernel64;
}
namespace small { 
enum class Source : int;
}
namespace small { 
enum class Output : int;
}
namespace small { 
template <int C, small::Source From, small::Output To> class ResidentBody;
}
namespace spatial_deep { 
template <int C, bool TiledY> class GroupedFfn;
}
namespace spatial_deep { 
template <int C, bool TiledY, bool TiledT> class HeadAttention;
}
namespace spatial_deep { 
template <int C, bool TiledY, bool TiledT> class Output;
}
namespace spatial_deep { 
template <int C> class PoolDown;
}
namespace spatial_deep { 
template <int C> class DownProjection;
}
namespace spatial_deep { 
template <int C> class UpBlend;
}
namespace spatial_deep { 
template <int C, bool TiledMid> class GroupedMiddle;
}
namespace spatial_deep { 
template <int C, bool TiledOut, bool TiledMid> class Contract;
}

namespace sycl {
inline namespace _V1 {
namespace detail {
// names of all kernels defined in the corresponding source
static constexpr
const char* const kernel_names[] = {
  "_ZTS13DeepSplitDown",
  "_ZTS11DeepVitHead",
  "_ZTS12DeepVitBlend",
  "_ZTS7SplitL0ILi8EE",
  "_ZTS5DenseILi3EE",
  "_ZTS16DeepSplitUnshift",
  "_ZTS14DeepSplitShift",
  "_ZTS5DenseILi4EE",
  "_ZTS5DenseILi0EE",
  "_ZTS8DenseN16ILi1ELi16EE",
  "_ZTS8DenseN16ILi1ELi32EE",
  "_ZTS6VitQkvILb0EE",
  "_ZTS7VitAttnILi8EE",
  "_ZTS7VitAttnILi16EE",
  "_ZTS8DenseN16ILi2ELi16EE",
  "_ZTS8DenseN16ILi2ELi32EE",
  "_ZTSN5small16UpsampleKernel64E",
  "_ZTSN5small12ResidentBodyILi32ELNS_6SourceE3ELNS_6OutputE2EEE",
  "_ZTSN5small12ResidentBodyILi32ELNS_6SourceE2ELNS_6OutputE0EEE",
  "_ZTSN5small12ResidentBodyILi32ELNS_6SourceE1ELNS_6OutputE0EEE",
  "_ZTSN5small12ResidentBodyILi32ELNS_6SourceE0ELNS_6OutputE1EEE",
  "_ZTSN5small12ResidentBodyILi64ELNS_6SourceE0ELNS_6OutputE1EEE",
  "_ZTSN5small12ResidentBodyILi32ELNS_6SourceE0ELNS_6OutputE0EEE",
  "_ZTSN5small12ResidentBodyILi64ELNS_6SourceE0ELNS_6OutputE0EEE",
  "_ZTSN12spatial_deep10GroupedFfnILi128ELb0EEE",
  "_ZTSN12spatial_deep13HeadAttentionILi128ELb0ELb0EEE",
  "_ZTSN12spatial_deep6OutputILi128ELb0ELb0EEE",
  "_ZTSN12spatial_deep8PoolDownILi128EEE",
  "_ZTSN12spatial_deep14DownProjectionILi128EEE",
  "_ZTSN12spatial_deep10GroupedFfnILi256ELb0EEE",
  "_ZTSN12spatial_deep13HeadAttentionILi256ELb0ELb0EEE",
  "_ZTSN12spatial_deep6OutputILi256ELb0ELb0EEE",
  "_ZTSN12spatial_deep8PoolDownILi256EEE",
  "_ZTSN12spatial_deep14DownProjectionILi256EEE",
  "_ZTSN12spatial_deep7UpBlendILi256EEE",
  "_ZTSN12spatial_deep13GroupedMiddleILi256ELb0EEE",
  "_ZTSN12spatial_deep8ContractILi256ELb0ELb0EEE",
  "_ZTSN12spatial_deep7UpBlendILi128EEE",
  "_ZTSN12spatial_deep13GroupedMiddleILi128ELb1EEE",
  "_ZTSN12spatial_deep8ContractILi128ELb0ELb1EEE",
  "",
};

static constexpr unsigned kernel_args_sizes[] = {12, 4, 10, 5, 6, 10, 10, 6, 4, 6, 6, 5, 4, 4, 6, 6, 7, 16, 16, 17, 17, 16, 14, 13, 7, 5, 6, 6, 4, 7, 5, 6, 6, 4, 7, 5, 6, 7, 5, 6, 4294967295, 
};

// array representing signatures of all kernels defined in the
// corresponding source
static constexpr
const kernel_param_desc_t kernel_signatures[] = {
  //--- _ZTS13DeepSplitDown
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_std_layout, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_std_layout, 4, 64 },
  { kernel_param_kind_t::kind_std_layout, 4, 68 },
  { kernel_param_kind_t::kind_std_layout, 4, 72 },
  { kernel_param_kind_t::kind_std_layout, 4, 76 },

  //--- _ZTS11DeepVitHead
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },

  //--- _ZTS12DeepVitBlend
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_std_layout, 8, 32 },
  { kernel_param_kind_t::kind_std_layout, 4, 40 },
  { kernel_param_kind_t::kind_std_layout, 4, 44 },
  { kernel_param_kind_t::kind_std_layout, 4, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 64 },

  //--- _ZTS7SplitL0ILi8EE
  { kernel_param_kind_t::kind_pointer, 8, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },

  //--- _ZTS5DenseILi3EE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },

  //--- _ZTS16DeepSplitUnshift
  { kernel_param_kind_t::kind_std_layout, 8, 0 },
  { kernel_param_kind_t::kind_std_layout, 4, 8 },
  { kernel_param_kind_t::kind_std_layout, 4, 12 },
  { kernel_param_kind_t::kind_std_layout, 4, 16 },
  { kernel_param_kind_t::kind_std_layout, 4, 20 },
  { kernel_param_kind_t::kind_std_layout, 4, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },

  //--- _ZTS14DeepSplitShift
  { kernel_param_kind_t::kind_std_layout, 8, 0 },
  { kernel_param_kind_t::kind_std_layout, 4, 8 },
  { kernel_param_kind_t::kind_std_layout, 4, 12 },
  { kernel_param_kind_t::kind_std_layout, 4, 16 },
  { kernel_param_kind_t::kind_std_layout, 4, 20 },
  { kernel_param_kind_t::kind_std_layout, 4, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },

  //--- _ZTS5DenseILi4EE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },

  //--- _ZTS5DenseILi0EE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },

  //--- _ZTS8DenseN16ILi1ELi16EE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },

  //--- _ZTS8DenseN16ILi1ELi32EE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },

  //--- _ZTS6VitQkvILb0EE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },

  //--- _ZTS7VitAttnILi8EE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_std_layout, 4, 4 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },

  //--- _ZTS7VitAttnILi16EE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_std_layout, 4, 4 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },

  //--- _ZTS8DenseN16ILi2ELi16EE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },

  //--- _ZTS8DenseN16ILi2ELi32EE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },

  //--- _ZTSN5small16UpsampleKernel64E
  { kernel_param_kind_t::kind_std_layout, 16, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_std_layout, 4, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },

  //--- _ZTSN5small12ResidentBodyILi32ELNS_6SourceE3ELNS_6OutputE2EEE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_std_layout, 16, 4 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 64 },
  { kernel_param_kind_t::kind_pointer, 8, 72 },
  { kernel_param_kind_t::kind_pointer, 8, 80 },
  { kernel_param_kind_t::kind_pointer, 8, 88 },
  { kernel_param_kind_t::kind_pointer, 8, 96 },
  { kernel_param_kind_t::kind_std_layout, 4, 104 },
  { kernel_param_kind_t::kind_pointer, 8, 112 },
  { kernel_param_kind_t::kind_pointer, 8, 120 },
  { kernel_param_kind_t::kind_std_layout, 12, 128 },

  //--- _ZTSN5small12ResidentBodyILi32ELNS_6SourceE2ELNS_6OutputE0EEE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_std_layout, 16, 4 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_std_layout, 12, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 72 },
  { kernel_param_kind_t::kind_pointer, 8, 80 },
  { kernel_param_kind_t::kind_pointer, 8, 88 },
  { kernel_param_kind_t::kind_pointer, 8, 96 },
  { kernel_param_kind_t::kind_pointer, 8, 104 },
  { kernel_param_kind_t::kind_pointer, 8, 112 },
  { kernel_param_kind_t::kind_pointer, 8, 120 },
  { kernel_param_kind_t::kind_pointer, 8, 128 },
  { kernel_param_kind_t::kind_pointer, 8, 136 },

  //--- _ZTSN5small12ResidentBodyILi32ELNS_6SourceE1ELNS_6OutputE0EEE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_std_layout, 16, 4 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_std_layout, 12, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 64 },
  { kernel_param_kind_t::kind_pointer, 8, 72 },
  { kernel_param_kind_t::kind_pointer, 8, 80 },
  { kernel_param_kind_t::kind_pointer, 8, 88 },
  { kernel_param_kind_t::kind_pointer, 8, 96 },
  { kernel_param_kind_t::kind_pointer, 8, 104 },
  { kernel_param_kind_t::kind_pointer, 8, 112 },
  { kernel_param_kind_t::kind_pointer, 8, 120 },
  { kernel_param_kind_t::kind_pointer, 8, 128 },
  { kernel_param_kind_t::kind_std_layout, 4, 136 },
  { kernel_param_kind_t::kind_pointer, 8, 144 },

  //--- _ZTSN5small12ResidentBodyILi32ELNS_6SourceE0ELNS_6OutputE1EEE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_std_layout, 16, 4 },
  { kernel_param_kind_t::kind_std_layout, 4, 20 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 64 },
  { kernel_param_kind_t::kind_pointer, 8, 72 },
  { kernel_param_kind_t::kind_pointer, 8, 80 },
  { kernel_param_kind_t::kind_pointer, 8, 88 },
  { kernel_param_kind_t::kind_std_layout, 4, 96 },
  { kernel_param_kind_t::kind_pointer, 8, 104 },
  { kernel_param_kind_t::kind_pointer, 8, 112 },
  { kernel_param_kind_t::kind_std_layout, 12, 120 },
  { kernel_param_kind_t::kind_pointer, 8, 136 },

  //--- _ZTSN5small12ResidentBodyILi64ELNS_6SourceE0ELNS_6OutputE1EEE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_std_layout, 16, 4 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 64 },
  { kernel_param_kind_t::kind_pointer, 8, 72 },
  { kernel_param_kind_t::kind_pointer, 8, 80 },
  { kernel_param_kind_t::kind_pointer, 8, 88 },
  { kernel_param_kind_t::kind_pointer, 8, 96 },
  { kernel_param_kind_t::kind_pointer, 8, 104 },
  { kernel_param_kind_t::kind_pointer, 8, 112 },
  { kernel_param_kind_t::kind_pointer, 8, 120 },
  { kernel_param_kind_t::kind_std_layout, 12, 128 },

  //--- _ZTSN5small12ResidentBodyILi32ELNS_6SourceE0ELNS_6OutputE0EEE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_std_layout, 16, 4 },
  { kernel_param_kind_t::kind_std_layout, 4, 20 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 64 },
  { kernel_param_kind_t::kind_pointer, 8, 72 },
  { kernel_param_kind_t::kind_pointer, 8, 80 },
  { kernel_param_kind_t::kind_pointer, 8, 88 },
  { kernel_param_kind_t::kind_std_layout, 4, 96 },
  { kernel_param_kind_t::kind_pointer, 8, 104 },

  //--- _ZTSN5small12ResidentBodyILi64ELNS_6SourceE0ELNS_6OutputE0EEE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_std_layout, 16, 4 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 64 },
  { kernel_param_kind_t::kind_pointer, 8, 72 },
  { kernel_param_kind_t::kind_pointer, 8, 80 },
  { kernel_param_kind_t::kind_pointer, 8, 88 },
  { kernel_param_kind_t::kind_pointer, 8, 96 },
  { kernel_param_kind_t::kind_pointer, 8, 104 },

  //--- _ZTSN12spatial_deep10GroupedFfnILi128ELb0EEE
  { kernel_param_kind_t::kind_std_layout, 28, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 64 },
  { kernel_param_kind_t::kind_pointer, 8, 72 },

  //--- _ZTSN12spatial_deep13HeadAttentionILi128ELb0ELb0EEE
  { kernel_param_kind_t::kind_pointer, 8, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },

  //--- _ZTSN12spatial_deep6OutputILi128ELb0ELb0EEE
  { kernel_param_kind_t::kind_std_layout, 28, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 64 },

  //--- _ZTSN12spatial_deep8PoolDownILi128EEE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_std_layout, 4, 4 },
  { kernel_param_kind_t::kind_std_layout, 4, 8 },
  { kernel_param_kind_t::kind_std_layout, 4, 12 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },

  //--- _ZTSN12spatial_deep14DownProjectionILi128EEE
  { kernel_param_kind_t::kind_pointer, 8, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_std_layout, 4, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },

  //--- _ZTSN12spatial_deep10GroupedFfnILi256ELb0EEE
  { kernel_param_kind_t::kind_std_layout, 28, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 64 },
  { kernel_param_kind_t::kind_pointer, 8, 72 },

  //--- _ZTSN12spatial_deep13HeadAttentionILi256ELb0ELb0EEE
  { kernel_param_kind_t::kind_pointer, 8, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },

  //--- _ZTSN12spatial_deep6OutputILi256ELb0ELb0EEE
  { kernel_param_kind_t::kind_std_layout, 28, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 64 },

  //--- _ZTSN12spatial_deep8PoolDownILi256EEE
  { kernel_param_kind_t::kind_std_layout, 4, 0 },
  { kernel_param_kind_t::kind_std_layout, 4, 4 },
  { kernel_param_kind_t::kind_std_layout, 4, 8 },
  { kernel_param_kind_t::kind_std_layout, 4, 12 },
  { kernel_param_kind_t::kind_pointer, 8, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },

  //--- _ZTSN12spatial_deep14DownProjectionILi256EEE
  { kernel_param_kind_t::kind_pointer, 8, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 8 },
  { kernel_param_kind_t::kind_std_layout, 4, 16 },
  { kernel_param_kind_t::kind_pointer, 8, 24 },

  //--- _ZTSN12spatial_deep7UpBlendILi256EEE
  { kernel_param_kind_t::kind_pointer, 8, 0 },
  { kernel_param_kind_t::kind_std_layout, 28, 8 },
  { kernel_param_kind_t::kind_std_layout, 4, 36 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 64 },

  //--- _ZTSN12spatial_deep13GroupedMiddleILi256ELb0EEE
  { kernel_param_kind_t::kind_std_layout, 28, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },

  //--- _ZTSN12spatial_deep8ContractILi256ELb0ELb0EEE
  { kernel_param_kind_t::kind_pointer, 8, 0 },
  { kernel_param_kind_t::kind_std_layout, 28, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 64 },

  //--- _ZTSN12spatial_deep7UpBlendILi128EEE
  { kernel_param_kind_t::kind_pointer, 8, 0 },
  { kernel_param_kind_t::kind_std_layout, 28, 8 },
  { kernel_param_kind_t::kind_std_layout, 4, 36 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 64 },

  //--- _ZTSN12spatial_deep13GroupedMiddleILi128ELb1EEE
  { kernel_param_kind_t::kind_std_layout, 28, 0 },
  { kernel_param_kind_t::kind_pointer, 8, 32 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },

  //--- _ZTSN12spatial_deep8ContractILi128ELb0ELb1EEE
  { kernel_param_kind_t::kind_pointer, 8, 0 },
  { kernel_param_kind_t::kind_std_layout, 28, 8 },
  { kernel_param_kind_t::kind_pointer, 8, 40 },
  { kernel_param_kind_t::kind_pointer, 8, 48 },
  { kernel_param_kind_t::kind_pointer, 8, 56 },
  { kernel_param_kind_t::kind_pointer, 8, 64 },

  { kernel_param_kind_t::kind_invalid, -987654321, -987654321 }, 
};

} // namespace detail
} // namespace _V1
} // namespace sycl
// Specializations of KernelInfo for kernel function types:
namespace sycl {
inline namespace _V1 {
namespace detail {
template <> struct KernelInfo<::DeepSplitDown> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS13DeepSplitDown"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 12; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+0];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "deep.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::DeepSplitDown";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 104;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 80; }
};
template <> struct KernelInfo<::DeepVitHead> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS11DeepVitHead"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 4; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+12];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "deep.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::DeepVitHead";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 152;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 32; }
};
template <> struct KernelInfo<::DeepVitBlend> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS12DeepVitBlend"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 10; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+16];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "deep.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::DeepVitBlend";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 174;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 72; }
};
template <> struct KernelInfo<::SplitL0<8>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS7SplitL0ILi8EE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 5; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+26];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "split_round1.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::SplitL0<8>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 10;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 40; }
};
template <> struct KernelInfo<::Dense<3>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS5DenseILi3EE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 6; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+31];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "native.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::Dense<3>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 376;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 48; }
};
template <> struct KernelInfo<::DeepSplitUnshift> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS16DeepSplitUnshift"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 10; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+37];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "deep.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::DeepSplitUnshift";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 52;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 64; }
};
template <> struct KernelInfo<::DeepSplitShift> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS14DeepSplitShift"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 10; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+47];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "deep.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::DeepSplitShift";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 52;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 64; }
};
template <> struct KernelInfo<::Dense<4>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS5DenseILi4EE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 6; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+57];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "native.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::Dense<4>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 376;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 48; }
};
template <> struct KernelInfo<::Dense<0>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS5DenseILi0EE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 4; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+63];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "native.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::Dense<0>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 376;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 32; }
};
template <> struct KernelInfo<::DenseN16<1, 16>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS8DenseN16ILi1ELi16EE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 6; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+67];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "native.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::DenseN16<1, 16>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 405;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 48; }
};
template <> struct KernelInfo<::DenseN16<1, 32>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS8DenseN16ILi1ELi32EE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 6; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+73];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "native.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::DenseN16<1, 32>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 405;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 48; }
};
template <> struct KernelInfo<::VitQkv<false>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS6VitQkvILb0EE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 5; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+79];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "vit.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::VitQkv<false>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 8;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 40; }
};
template <> struct KernelInfo<::VitAttn<8>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS7VitAttnILi8EE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 4; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+84];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "vit.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::VitAttn<8>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 32;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 24; }
};
template <> struct KernelInfo<::VitAttn<16>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS7VitAttnILi16EE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 4; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+88];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "vit.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::VitAttn<16>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 32;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 24; }
};
template <> struct KernelInfo<::DenseN16<2, 16>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS8DenseN16ILi2ELi16EE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 6; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+92];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "native.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::DenseN16<2, 16>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 405;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 48; }
};
template <> struct KernelInfo<::DenseN16<2, 32>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTS8DenseN16ILi2ELi32EE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 6; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+98];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "native.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::DenseN16<2, 32>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 405;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 48; }
};
template <> struct KernelInfo<::small::UpsampleKernel64> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN5small16UpsampleKernel64E"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 7; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+104];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "small_transition.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::small::UpsampleKernel64";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 153;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 64; }
};
template <> struct KernelInfo<::small::ResidentBody<32, static_cast<::small::Source>(3), static_cast<::small::Output>(2)>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN5small12ResidentBodyILi32ELNS_6SourceE3ELNS_6OutputE2EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 16; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+111];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "small.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::small::ResidentBody<32, static_cast<::small::Source>(3), static_cast<::small::Output>(2)>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 68;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 144; }
};
template <> struct KernelInfo<::small::ResidentBody<32, static_cast<::small::Source>(2), static_cast<::small::Output>(0)>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN5small12ResidentBodyILi32ELNS_6SourceE2ELNS_6OutputE0EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 16; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+127];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "small.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::small::ResidentBody<32, static_cast<::small::Source>(2), static_cast<::small::Output>(0)>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 68;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 144; }
};
template <> struct KernelInfo<::small::ResidentBody<32, static_cast<::small::Source>(1), static_cast<::small::Output>(0)>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN5small12ResidentBodyILi32ELNS_6SourceE1ELNS_6OutputE0EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 17; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+143];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "small.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::small::ResidentBody<32, static_cast<::small::Source>(1), static_cast<::small::Output>(0)>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 68;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 152; }
};
template <> struct KernelInfo<::small::ResidentBody<32, static_cast<::small::Source>(0), static_cast<::small::Output>(1)>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN5small12ResidentBodyILi32ELNS_6SourceE0ELNS_6OutputE1EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 17; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+160];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "small.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::small::ResidentBody<32, static_cast<::small::Source>(0), static_cast<::small::Output>(1)>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 68;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 144; }
};
template <> struct KernelInfo<::small::ResidentBody<64, static_cast<::small::Source>(0), static_cast<::small::Output>(1)>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN5small12ResidentBodyILi64ELNS_6SourceE0ELNS_6OutputE1EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 16; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+177];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "small.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::small::ResidentBody<64, static_cast<::small::Source>(0), static_cast<::small::Output>(1)>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 68;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 144; }
};
template <> struct KernelInfo<::small::ResidentBody<32, static_cast<::small::Source>(0), static_cast<::small::Output>(0)>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN5small12ResidentBodyILi32ELNS_6SourceE0ELNS_6OutputE0EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 14; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+193];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "small.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::small::ResidentBody<32, static_cast<::small::Source>(0), static_cast<::small::Output>(0)>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 68;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 112; }
};
template <> struct KernelInfo<::small::ResidentBody<64, static_cast<::small::Source>(0), static_cast<::small::Output>(0)>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN5small12ResidentBodyILi64ELNS_6SourceE0ELNS_6OutputE0EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 13; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+207];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "small.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::small::ResidentBody<64, static_cast<::small::Source>(0), static_cast<::small::Output>(0)>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 68;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 112; }
};
template <> struct KernelInfo<::spatial_deep::GroupedFfn<128, false>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep10GroupedFfnILi128ELb0EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 7; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+220];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_deep.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::GroupedFfn<128, false>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 276;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 80; }
};
template <> struct KernelInfo<::spatial_deep::HeadAttention<128, false, false>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep13HeadAttentionILi128ELb0ELb0EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 5; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+227];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_deep.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::HeadAttention<128, false, false>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 450;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 40; }
};
template <> struct KernelInfo<::spatial_deep::Output<128, false, false>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep6OutputILi128ELb0ELb0EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 6; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+232];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_deep.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::Output<128, false, false>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 372;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 72; }
};
template <> struct KernelInfo<::spatial_deep::PoolDown<128>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep8PoolDownILi128EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 6; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+238];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_transitions.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::PoolDown<128>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 71;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 32; }
};
template <> struct KernelInfo<::spatial_deep::DownProjection<128>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep14DownProjectionILi128EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 4; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+244];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_transitions.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::DownProjection<128>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 101;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 32; }
};
template <> struct KernelInfo<::spatial_deep::GroupedFfn<256, false>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep10GroupedFfnILi256ELb0EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 7; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+248];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_deep.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::GroupedFfn<256, false>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 276;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 80; }
};
template <> struct KernelInfo<::spatial_deep::HeadAttention<256, false, false>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep13HeadAttentionILi256ELb0ELb0EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 5; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+255];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_deep.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::HeadAttention<256, false, false>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 450;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 40; }
};
template <> struct KernelInfo<::spatial_deep::Output<256, false, false>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep6OutputILi256ELb0ELb0EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 6; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+260];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_deep.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::Output<256, false, false>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 372;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 72; }
};
template <> struct KernelInfo<::spatial_deep::PoolDown<256>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep8PoolDownILi256EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 6; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+266];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_transitions.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::PoolDown<256>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 71;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 32; }
};
template <> struct KernelInfo<::spatial_deep::DownProjection<256>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep14DownProjectionILi256EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 4; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+272];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_transitions.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::DownProjection<256>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 101;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 32; }
};
template <> struct KernelInfo<::spatial_deep::UpBlend<256>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep7UpBlendILi256EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 7; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+276];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_transitions.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::UpBlend<256>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 21;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 72; }
};
template <> struct KernelInfo<::spatial_deep::GroupedMiddle<256, false>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep13GroupedMiddleILi256ELb0EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 5; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+283];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_deep.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::GroupedMiddle<256, false>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 236;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 64; }
};
template <> struct KernelInfo<::spatial_deep::Contract<256, false, false>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep8ContractILi256ELb0ELb0EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 6; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+288];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_deep.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::Contract<256, false, false>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 319;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 72; }
};
template <> struct KernelInfo<::spatial_deep::UpBlend<128>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep7UpBlendILi128EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 7; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+294];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_transitions.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::UpBlend<128>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 21;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 72; }
};
template <> struct KernelInfo<::spatial_deep::GroupedMiddle<128, true>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep13GroupedMiddleILi128ELb1EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 5; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+301];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_deep.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::GroupedMiddle<128, true>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 236;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 64; }
};
template <> struct KernelInfo<::spatial_deep::Contract<128, false, true>> {
  __SYCL_DLL_LOCAL
  static constexpr const char* getName() { return "_ZTSN12spatial_deep8ContractILi128ELb0ELb1EEE"; }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getNumParams() { return 6; }
  __SYCL_DLL_LOCAL
  static constexpr const kernel_param_desc_t& getParamDesc(unsigned i) {
    return kernel_signatures[i+306];
  }
  __SYCL_DLL_LOCAL
  static constexpr bool isESIMD() { return 1; }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFileName() {
#ifndef NDEBUG
    return "spatial_deep.hpp";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr const char* getFunctionName() {
#ifndef NDEBUG
    return "::spatial_deep::Contract<128, false, true>";
#else
    return "";
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getLineNumber() {
#ifndef NDEBUG
    return 319;
#else
    return 0;
#endif
  }
  __SYCL_DLL_LOCAL
  static constexpr unsigned getColumnNumber() {
#ifndef NDEBUG
    return 7;
#else
    return 0;
#endif
  }
  // Returns the size of the kernel object in bytes.
  __SYCL_DLL_LOCAL
  static constexpr long long getKernelSize() { return 72; }
};

} // namespace detail
} // namespace _V1
} // namespace sycl
