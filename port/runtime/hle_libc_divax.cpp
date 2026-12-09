// divax-port — libc HLE（DIVA X / CUSA02908，112 个导入）
//
// DIVA X 静态链接了一部分 C/C++ 运行时（名字带 internal_ 前缀的即 PS4 SDK 的
// 内联实现导出），其余走 libc 导出。这里把它们映射到宿主 glibc/libstdc++：
//
//   - 字符串/内存/数学：一一对应，internal_* 与裸名等价。
//   - stdio：guest 的 FILE* 直接用宿主 FILE*（指针恒等映射），不需要影子结构。
//   - 变参 printf/fprintf/snprintf：guest 的 va_list 无法跨 HLE 重建，因此按格式串
//     自己走一遍——整数参取自整数寄存器/栈，浮点参取自 XMM0..7。覆盖率足够
//     覆盖游戏日志；%n 与位置参数不支持。
//   - C++ ABI（operator new/delete、__cxa_*、std::_X*）：转到宿主 libstdc++，
//     其中"抛异常"类（_Xbad_alloc 等）只记录不抛——跨 HLE 边界抛 C++ 异常不可行。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_libc_divax.h"

#include "divaft/divax_guest_call.h"
#include "divaft/hle_common.h"
#include "divaft/hle_fios_divax.h"

#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <ctime>
#include <new>
#include <string>
#include <vector>

namespace divaft {
namespace {

// float 参在 XMM 槽里的低 32 位
inline float F32(const double* fp, unsigned i) {
  const uint64_t bits = fp ? *reinterpret_cast<const uint64_t*>(&fp[i]) : 0;
  float f;
  std::memcpy(&f, &bits, sizeof(f));
  return f;
}

inline double F64(const double* fp, unsigned i) { return fp ? fp[i] : 0.0; }

inline void RetF32(HleReturn* r, float v) {
  if (!r) return;
  uint32_t bits;
  std::memcpy(&bits, &v, sizeof(bits));
  r->xmm0 = bits;
  r->fp = true;
}

inline void RetF64(HleReturn* r, double v) {
  if (!r) return;
  std::memcpy(&r->xmm0, &v, sizeof(v));
  r->fp = true;
}

// ---------------------------------------------------------------------------
// 变参格式化
// ---------------------------------------------------------------------------
// 从整数参数组取第 n 个可变参（a[0] 是格式串，所以从 a[1] 开始）。
struct VarArgs {
  const uint64_t* a;
  unsigned count;
  unsigned next = 1;
  const double* fp;
  unsigned fp_next = 0;

  uint64_t Int() {
    if (!a || next >= count) return 0;
    return a[next++];
  }
  double Fp() { return F64(fp, fp_next++); }
};

// guest 的 va_list 是**不透明**的寄存器保存区指针，长度无从得知。
// 按格式串里实际用到的整数转换个数定量取参，别盲目读满 15 个字：
// 调用方常常只在小栈数组里塞了两三个参数，读满会越界。
size_t CountIntConversions(const char* fmt) {
  size_t need = 0;
  for (const char* p = fmt; p && *p; ++p) {
    if (*p != '%') continue;
    ++p;
    if (*p == '%') continue;
    while (*p && std::strchr("-+ #0'", *p)) ++p;
    while (*p && (std::isdigit(static_cast<unsigned char>(*p)) || *p == '.' || *p == '*')) ++p;
    while (*p && std::strchr("hljztL", *p)) ++p;
    if (!*p) break;
    // 浮点转换走 XMM 槽（fp 数组），不占整数参
    if (!std::strchr("eEfFgGaA", *p)) ++need;
  }
  return need;
}

std::string FormatVarargs(const char* fmt, VarArgs& va) {
  std::string out;
  if (!fmt) return out;
  for (const char* p = fmt; *p;) {
    if (*p != '%') {
      out.push_back(*p++);
      continue;
    }
    const char* start = p++;
    if (*p == '%') {
      out.push_back('%');
      ++p;
      continue;
    }
    // flags / width / precision / length
    std::string spec = "%";
    while (*p && std::strchr("-+ #0", *p)) spec.push_back(*p++);
    if (*p == '*') {
      spec += std::to_string(static_cast<int>(va.Int()));
      ++p;
    } else {
      while (std::isdigit(static_cast<unsigned char>(*p))) spec.push_back(*p++);
    }
    if (*p == '.') {
      spec.push_back(*p++);
      if (*p == '*') {
        spec += std::to_string(static_cast<int>(va.Int()));
        ++p;
      } else {
        while (std::isdigit(static_cast<unsigned char>(*p))) spec.push_back(*p++);
      }
    }
    int len = 0;  // 0=int 1=long 2=long long 3=size_t 4=short 5=char
    bool wide = false;
    for (;; ++p) {
      if (*p == 'l') {
        ++len;
        if (len > 2) len = 2;
      } else if (*p == 'h') {
        len = 4;
      } else if (*p == 'z') {
        len = 3;
      } else if (*p == 'j' || *p == 't') {
        len = 2;
      } else if (*p == 'L' || *p == 'q') {
        len = 2;
      } else if (*p == 'w') {
        wide = true;
      } else {
        break;
      }
    }
    char conv = *p;
    if (!conv) break;
    ++p;
    char buf[512];
    switch (conv) {
      case 'd':
      case 'i': {
        const long long v = static_cast<long long>(va.Int());
        if (len >= 2) std::snprintf(buf, sizeof(buf), (spec + "lld").c_str(), v);
        else if (len == 1) std::snprintf(buf, sizeof(buf), (spec + "ld").c_str(), static_cast<long>(v));
        else std::snprintf(buf, sizeof(buf), (spec + "d").c_str(), static_cast<int>(v));
        out += buf;
        break;
      }
      case 'u':
      case 'o':
      case 'x':
      case 'X': {
        const unsigned long long v = static_cast<unsigned long long>(va.Int());
        std::string s2 = spec;
        s2.push_back('l');
        s2.push_back('l');
        s2.push_back(conv);
        std::snprintf(buf, sizeof(buf), s2.c_str(), v);
        out += buf;
        break;
      }
      case 'c':
        std::snprintf(buf, sizeof(buf), (spec + "c").c_str(), static_cast<int>(va.Int()));
        out += buf;
        break;
      case 's': {
        if (wide) {
          const wchar_t* w = reinterpret_cast<const wchar_t*>(va.Int());
          char tmp[1024] = {};
          if (w) std::wcstombs(tmp, w, sizeof(tmp) - 1);
          out += tmp;
        } else {
          const char* s = reinterpret_cast<const char*>(va.Int());
          std::snprintf(buf, sizeof(buf), (spec + "s").c_str(), s ? s : "(null)");
          out += buf;
        }
        break;
      }
      case 'p': {
        std::snprintf(buf, sizeof(buf), "%p", reinterpret_cast<void*>(va.Int()));
        out += buf;
        break;
      }
      case 'f':
      case 'F':
      case 'e':
      case 'E':
      case 'g':
      case 'G':
      case 'a':
      case 'A': {
        const double v = va.Fp();
        std::snprintf(buf, sizeof(buf), (spec + conv).c_str(), v);
        out += buf;
        break;
      }
      case 'n':
        (void)va.Int();  // 不支持写回，仍要吃掉一个参数
        break;
      default:
        out.append(start, static_cast<size_t>(p - start));
        break;
    }
  }
  return out;
}

// ---------------------------------------------------------------------------
// C++ ABI 桩用的静态对象
// ---------------------------------------------------------------------------
alignas(16) unsigned char g_locale_obj[64];
alignas(16) unsigned char g_iostream_category[64];
thread_local int g_fake_ctype[384];

void ReportCxxThrow(const char* what) {
  std::fprintf(stderr, "[HLE] libc: %s（跨 HLE 边界无法抛 C++ 异常，已忽略）\n", what);
}

}  // namespace

size_t RegisterLibcDivaxHle(HleWire& wire) {
  Registrar r(wire, "libc");

  // ── 内存 ──────────────────────────────────────────────────────────────────
  r.Add("gQX+4GDQjpM", "malloc", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(std::malloc(static_cast<size_t>(a[0])));
  });
  r.Add("2X5agFjKxMc", "calloc", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(std::calloc(static_cast<size_t>(a[0]), static_cast<size_t>(a[1])));
  });
  r.Add("Y7aJ1uydPMo", "realloc", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(std::realloc(reinterpret_cast<void*>(a[0]), static_cast<size_t>(a[1])));
  });
  r.Add("tIhsqj0qsFE", "free", [](const uint64_t* a, unsigned) -> uint64_t {
    std::free(reinterpret_cast<void*>(a[0]));
    return 0;
  });

  // ── 字符串 / 内存块 ───────────────────────────────────────────────────────
  r.Add("Q3VBxCXhUHs", "internal_memcpy", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(std::memcpy(reinterpret_cast<void*>(a[0]),
                                                  reinterpret_cast<const void*>(a[1]),
                                                  static_cast<size_t>(a[2])));
  });
  r.Add("+P6FRGH4LfA", "internal_memmove", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(std::memmove(reinterpret_cast<void*>(a[0]),
                                                   reinterpret_cast<const void*>(a[1]),
                                                   static_cast<size_t>(a[2])));
  });
  r.Add("8zTFvBIAIN8", "internal_memset", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(std::memset(reinterpret_cast<void*>(a[0]),
                                                  static_cast<int>(a[1]),
                                                  static_cast<size_t>(a[2])));
  });
  r.Add("DfivPArhucg", "internal_memcmp", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(static_cast<int64_t>(std::memcmp(
        reinterpret_cast<const void*>(a[0]), reinterpret_cast<const void*>(a[1]),
        static_cast<size_t>(a[2]))));
  });
  r.Add("8u8lPzUEq+U", "memchr", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(
        std::memchr(reinterpret_cast<const void*>(a[0]), static_cast<int>(a[1]),
                    static_cast<size_t>(a[2])));
  });
  r.Add("j4ViWNHEgww", "internal_strlen", [](const uint64_t* a, unsigned) -> uint64_t {
    return a[0] ? std::strlen(reinterpret_cast<const char*>(a[0])) : 0;
  });
  r.Add("Ovb2dSJOAuE", "internal_strcmp", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(static_cast<int64_t>(
        std::strcmp(reinterpret_cast<const char*>(a[0]), reinterpret_cast<const char*>(a[1]))));
  });
  r.Add("aesyjrHVWy4", "internal_strncmp", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(static_cast<int64_t>(std::strncmp(
        reinterpret_cast<const char*>(a[0]), reinterpret_cast<const char*>(a[1]),
        static_cast<size_t>(a[2]))));
  });
  r.Add("6sJWiWSRuqk", "internal_strncpy", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(std::strncpy(reinterpret_cast<char*>(a[0]),
                                                   reinterpret_cast<const char*>(a[1]),
                                                   static_cast<size_t>(a[2])));
  });
  r.Add("Ls4tzzhimqQ", "internal_strcat", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(std::strcat(reinterpret_cast<char*>(a[0]),
                                                  reinterpret_cast<const char*>(a[1])));
  });
  r.Add("kiZSXIWd9vg", "strcpy", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(std::strcpy(reinterpret_cast<char*>(a[0]),
                                                  reinterpret_cast<const char*>(a[1])));
  });
  r.Add("viiwFMaNamA", "strstr", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[0] || !a[1]) return 0;
    return reinterpret_cast<uint64_t>(std::strstr(reinterpret_cast<const char*>(a[0]),
                                                  reinterpret_cast<const char*>(a[1])));
  });
  r.Add("RIa6GnWp+iU", "strerror", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(std::strerror(static_cast<int>(a[0])));
  });
  r.Add("AEJdIVZTEmo", "qsort", [](const uint64_t* a, unsigned) -> uint64_t {
    // (base, n, size, cmp)：cmp 是 guest 函数，必须回调 guest 才能比较。
    const uint64_t base = a[0], n = a[1], size = a[2], cmp = a[3];
    if (!base || n < 2 || size == 0 || !cmp) return 0;
    if (!DivaxHasGuestInvoke()) {
      std::fprintf(stderr, "[HLE] libc: qsort 无 guest 调用器，未排序\n");
      return 0;
    }
    // 简单插入排序：比较次数 O(n²)，但只需要一个 guest 回调点，且 n 通常很小。
    auto* bytes = reinterpret_cast<unsigned char*>(base);
    std::vector<unsigned char> key(size);
    for (uint64_t i = 1; i < n; ++i) {
      std::memcpy(key.data(), bytes + i * size, size);
      uint64_t j = i;
      while (j > 0) {
        const uint64_t ab[2] = {reinterpret_cast<uint64_t>(bytes + (j - 1) * size),
                                reinterpret_cast<uint64_t>(key.data())};
        const int64_t c = static_cast<int64_t>(DivaxInvokeGuest(cmp, ab, 2));
        if (c <= 0) break;
        std::memmove(bytes + j * size, bytes + (j - 1) * size, size);
        --j;
      }
      std::memcpy(bytes + j * size, key.data(), size);
    }
    return 0;
  });

  // ── stdio ─────────────────────────────────────────────────────────────────
  r.Add("xeYO4u7uyJ0", "internal_fopen", [](const uint64_t* a, unsigned) -> uint64_t {
    const std::string path = DivaxFiosMapPath(ReadStr(a[0]));
    return reinterpret_cast<uint64_t>(std::fopen(path.c_str(), reinterpret_cast<const char*>(a[1])));
  });
  r.Add("NL836gOLANs", "fopen_s", [](const uint64_t* a, unsigned) -> uint64_t {
    // (FILE** pFile, path, mode)
    const std::string path = DivaxFiosMapPath(ReadStr(a[1]));
    FILE* f = std::fopen(path.c_str(), reinterpret_cast<const char*>(a[2]));
    if (a[0]) Store<uint64_t>(a[0], reinterpret_cast<uint64_t>(f));
    return f ? 0 : 22;
  });
  r.Add("uodLYyUip20", "internal_fclose", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(static_cast<int64_t>(
        std::fclose(reinterpret_cast<FILE*>(a[0]))));
  });
  r.Add("lbB+UlZqVG0", "internal_fread", [](const uint64_t* a, unsigned) -> uint64_t {
    return std::fread(reinterpret_cast<void*>(a[0]), static_cast<size_t>(a[1]),
                      static_cast<size_t>(a[2]), reinterpret_cast<FILE*>(a[3]));
  });
  r.Add("MpxhMh8QFro", "fwrite", [](const uint64_t* a, unsigned) -> uint64_t {
    return std::fwrite(reinterpret_cast<const void*>(a[0]), static_cast<size_t>(a[1]),
                       static_cast<size_t>(a[2]), reinterpret_cast<FILE*>(a[3]));
  });
  r.Add("rQFVBXp-Cxg", "internal_fseek", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(static_cast<int64_t>(std::fseek(
        reinterpret_cast<FILE*>(a[0]), static_cast<long>(a[1]), static_cast<int>(a[2]))));
  });
  r.Add("Qazy8LmXTvw", "ftell", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(static_cast<int64_t>(std::ftell(reinterpret_cast<FILE*>(a[0]))));
  });
  r.Add("MUjC4lbHrK4", "internal_fflush", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(static_cast<int64_t>(std::fflush(reinterpret_cast<FILE*>(a[0]))));
  });
  r.Add("LxcEU+ICu8U", "feof", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(std::feof(reinterpret_cast<FILE*>(a[0])) != 0);
  });
  r.Add("AEuF3F2f8TA", "fgetc", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(static_cast<int64_t>(std::fgetc(reinterpret_cast<FILE*>(a[0]))));
  });
  r.Add("aZK8lNei-Qw", "fputc", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(static_cast<int64_t>(
        std::fputc(static_cast<int>(a[0]), reinterpret_cast<FILE*>(a[1]))));
  });
  r.Add("QrZZdJ8XsX0", "fputs", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(static_cast<int64_t>(
        std::fputs(reinterpret_cast<const char*>(a[0]), reinterpret_cast<FILE*>(a[1]))));
  });
  r.Add("YQ0navp+YIc", "puts", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(static_cast<int64_t>(std::puts(reinterpret_cast<const char*>(a[0]))));
  });
  r.Add("SHlt7EhOtqA", "fgetpos", [](const uint64_t* a, unsigned) -> uint64_t {
    // guest 的 fpos_t 是 8 字节偏移
    const long pos = std::ftell(reinterpret_cast<FILE*>(a[0]));
    if (pos < 0) return static_cast<uint64_t>(static_cast<int64_t>(-1));
    Store<int64_t>(a[1], pos);
    return 0;
  });
  r.Add("7PkSz+qnTto", "fsetpos", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(static_cast<int64_t>(
        std::fseek(reinterpret_cast<FILE*>(a[0]), static_cast<long>(Load<int64_t>(a[1])), SEEK_SET)));
  });
  r.Add("-LFO7jhD5CE", "ungetc", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(static_cast<int64_t>(
        std::ungetc(static_cast<int>(a[0]), reinterpret_cast<FILE*>(a[1]))));
  });
  r.Add("QMFyLoqNxIg", "setvbuf", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(static_cast<int64_t>(
        std::setvbuf(reinterpret_cast<FILE*>(a[0]), reinterpret_cast<char*>(a[1]),
                     static_cast<int>(a[2]), static_cast<size_t>(a[3]))));
  });
  // 变参：printf / fprintf / snprintf
  r.AddExt("hcuQgD53UxM", "printf", [](const uint64_t* a, unsigned n, const double* fp,
                                       HleReturn*) -> uint64_t {
    VarArgs va{a, n, 1, fp, 0};
    const std::string s = FormatVarargs(reinterpret_cast<const char*>(a[0]), va);
    std::fwrite(s.data(), 1, s.size(), stdout);
    return s.size();
  });
  r.AddExt("fffwELXNVFA", "fprintf", [](const uint64_t* a, unsigned n, const double* fp,
                                        HleReturn*) -> uint64_t {
    VarArgs va{a, n, 2, fp, 0};
    const std::string s = FormatVarargs(reinterpret_cast<const char*>(a[1]), va);
    std::fwrite(s.data(), 1, s.size(), reinterpret_cast<FILE*>(a[0]));
    return s.size();
  });
  r.AddExt("Q2V+iqvjgC0", "vsnprintf", [](const uint64_t* a, unsigned, const double* fp,
                                          HleReturn*) -> uint64_t {
    // (buf, size, fmt, va_list)：guest 的 va_list 是寄存器保存区指针，这里按
    // "整数参紧跟格式串" 的约定从 va_list 指向的数组取（x86-64 SysV 的溢出区布局）。
    char* buf = reinterpret_cast<char*>(a[0]);
    const size_t cap = static_cast<size_t>(a[1]);
    if (!buf || cap == 0) return 0;
    uint64_t fake[16] = {};
    fake[0] = a[2];
    const auto* va_ptr = reinterpret_cast<const uint64_t*>(a[3]);
    const size_t need = CountIntConversions(reinterpret_cast<const char*>(a[2]));
    const size_t take = need < 15 ? need : 15;
    for (size_t i = 0; i < take; ++i) fake[i + 1] = va_ptr ? va_ptr[i] : 0;
    VarArgs va{fake, 16, 1, fp, 0};
    const std::string s = FormatVarargs(reinterpret_cast<const char*>(a[2]), va);
    const size_t copy = s.size() < cap - 1 ? s.size() : cap - 1;
    std::memcpy(buf, s.data(), copy);
    buf[copy] = '\0';
    return s.size();
  });
  r.Add("vZkmJmvqueY", "internal__Lockfilelock", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("0x7rx8TKy2Y", "internal__Unlockfilelock", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("kALvdgEv5ME", "_Locksyslock", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("9nf8joUTSaQ", "_Unlocksyslock", [](const uint64_t*, unsigned) -> uint64_t { return 0; });

  // ── 数学（float 参在 XMM 低 32 位，返回写 XMM0）────────────────────────────
  r.AddExt("Q+xU11-h0xQ", "sqrtf", [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
    RetF32(ret, std::sqrt(F32(fp, 0)));
    return 0;
  });
  r.AddExt("GAUuLKGhsCw", "ceilf", [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
    RetF32(ret, std::ceil(F32(fp, 0)));
    return 0;
  });
  r.AddExt("mKhVDmYciWA", "floorf", [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
    RetF32(ret, std::floor(F32(fp, 0)));
    return 0;
  });
  r.AddExt("DDHG1a6+3q0", "roundf", [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
    RetF32(ret, std::round(F32(fp, 0)));
    return 0;
  });
  r.AddExt("88Vv-AzHVj8", "fmodf", [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
    RetF32(ret, std::fmod(F32(fp, 0), F32(fp, 1)));
    return 0;
  });
  r.AddExt("QI-x0SL8jhw", "internal_acosf",
           [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
             RetF32(ret, std::acos(F32(fp, 0)));
             return 0;
           });
  r.AddExt("GZWjF-YIFFk", "internal_asinf",
           [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
             RetF32(ret, std::asin(F32(fp, 0)));
             return 0;
           });
  r.AddExt("weDug8QD-lE", "internal_atanf",
           [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
             RetF32(ret, std::atan(F32(fp, 0)));
             return 0;
           });
  r.AddExt("ZE6RNL+eLbk", "internal_tanf",
           [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
             RetF32(ret, std::tan(F32(fp, 0)));
             return 0;
           });
  r.AddExt("8zsu04XNsZ4", "internal_expf",
           [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
             RetF32(ret, std::exp(F32(fp, 0)));
             return 0;
           });
  r.AddExt("1D0H2KNjshE", "internal_powf",
           [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
             RetF32(ret, std::pow(F32(fp, 0), F32(fp, 1)));
             return 0;
           });
  r.AddExt("OXmauLdQ8kY", "internal_atan",
           [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
             RetF64(ret, std::atan(F64(fp, 0)));
             return 0;
           });
  r.AddExt("NVadfnzQhHQ", "internal_exp",
           [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
             RetF64(ret, std::exp(F64(fp, 0)));
             return 0;
           });
  r.AddExt("9LCjpWyQ5Zc", "internal_pow",
           [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
             RetF64(ret, std::pow(F64(fp, 0), F64(fp, 1)));
             return 0;
           });
  r.AddExt("pKwslsMUmSk", "fmod", [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
    RetF64(ret, std::fmod(F64(fp, 0), F64(fp, 1)));
    return 0;
  });
  r.AddExt("cCXjU72Z0Ow", "_Sin", [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
    RetF64(ret, std::sin(F64(fp, 0)));
    return 0;
  });
  r.AddExt("ZtjspkJQ+vw", "_FSin", [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
    RetF32(ret, std::sin(F32(fp, 0)));
    return 0;
  });
  r.AddExt("zXCi78bYrEI", "_Log", [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
    RetF64(ret, std::log(F64(fp, 0)));
    return 0;
  });
  r.AddExt("jjjRS7l1MPM", "_FLog", [](const uint64_t*, unsigned, const double* fp, HleReturn* ret) {
    RetF32(ret, std::log(F32(fp, 0)));
    return 0;
  });
  r.AddExt("0WMHDb5Dt94", "modf", [](const uint64_t* a, unsigned, const double* fp, HleReturn* ret) {
    double ip = 0;
    const double frac = std::modf(F64(fp, 0), &ip);
    if (a[0]) Store<double>(a[0], ip);
    RetF64(ret, frac);
    return 0;
  });
  r.AddExt("3+UPM-9E6xY", "modff", [](const uint64_t* a, unsigned, const double* fp, HleReturn* ret) {
    float ip = 0;
    const float frac = ::modff(F32(fp, 0), &ip);
    if (a[0]) Store<float>(a[0], ip);
    RetF32(ret, frac);
    return 0;
  });
  r.AddExt("JrwFIMzKNr0", "ldexp", [](const uint64_t* a, unsigned, const double* fp, HleReturn* ret) {
    RetF64(ret, std::ldexp(F64(fp, 0), static_cast<int>(a[0])));
    return 0;
  });
  r.AddExt("gfP0im5Z3g0", "ldiv", [](const uint64_t* a, unsigned, const double*, HleReturn* ret) {
    const int64_t q = static_cast<int64_t>(a[0]) / static_cast<int64_t>(a[1]);
    const int64_t m = static_cast<int64_t>(a[0]) % static_cast<int64_t>(a[1]);
    if (ret) {
      ret->rdx = static_cast<uint64_t>(m);
      ret->rdx_set = true;
    }
    return static_cast<uint64_t>(q);
  });

  // ── 随机数 / 时间 ─────────────────────────────────────────────────────────
  r.Add("cpCOXWMgha0", "rand", [](const uint64_t*, unsigned) -> uint64_t { return std::rand(); });
  r.Add("VPbJwTCgME0", "srand", [](const uint64_t* a, unsigned) -> uint64_t {
    std::srand(static_cast<unsigned>(a[0]));
    return 0;
  });
  r.Add("wLlFkwG9UcQ", "time", [](const uint64_t* a, unsigned) -> uint64_t {
    const std::time_t t = std::time(nullptr);
    if (a[0]) Store<int64_t>(a[0], static_cast<int64_t>(t));
    return static_cast<uint64_t>(t);
  });
  r.Add("efhK-YSUYYQ", "localtime", [](const uint64_t* a, unsigned) -> uint64_t {
    // guest 的 struct tm 是 9 个 int（36 字节），与宿主布局一致
    const std::time_t t = static_cast<std::time_t>(Load<int64_t>(a[0]));
    std::tm tmv{};
    if (!localtime_r(&t, &tmv)) return 0;
    static thread_local std::tm out;
    out = tmv;
    return reinterpret_cast<uint64_t>(&out);
  });
  r.Add("n7AepwR0s34", "mktime", [](const uint64_t* a, unsigned) -> uint64_t {
    std::tm tmv{};
    LoadBytes(a[0], &tmv, sizeof(tmv));
    return static_cast<uint64_t>(static_cast<int64_t>(std::mktime(&tmv)));
  });
  r.Add("Av3zjWi64Kw", "strftime", [](const uint64_t* a, unsigned) -> uint64_t {
    // (buf, maxsize, fmt, const tm*)
    std::tm tmv{};
    LoadBytes(a[3], &tmv, sizeof(tmv));
    return std::strftime(reinterpret_cast<char*>(a[0]), static_cast<size_t>(a[1]),
                         reinterpret_cast<const char*>(a[2]), &tmv);
  });

  // ── 宽字符 ────────────────────────────────────────────────────────────────
  r.Add("WkkeywLJcgU", "wcslen", [](const uint64_t* a, unsigned) -> uint64_t {
    return a[0] ? std::wcslen(reinterpret_cast<const wchar_t*>(a[0])) : 0;
  });
  r.Add("fnUEjBCNRVU", "wmemchr", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(std::wmemchr(reinterpret_cast<const wchar_t*>(a[0]),
                                                   static_cast<wchar_t>(a[1]),
                                                   static_cast<size_t>(a[2])));
  });
  r.Add("QJ5xVfKkni0", "wmemcmp", [](const uint64_t* a, unsigned) -> uint64_t {
    return static_cast<uint64_t>(static_cast<int64_t>(
        std::wmemcmp(reinterpret_cast<const wchar_t*>(a[0]),
                     reinterpret_cast<const wchar_t*>(a[1]), static_cast<size_t>(a[2]))));
  });
  r.Add("fL3O02ypZFE", "wmemcpy", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(std::wmemcpy(reinterpret_cast<wchar_t*>(a[0]),
                                                   reinterpret_cast<const wchar_t*>(a[1]),
                                                   static_cast<size_t>(a[2])));
  });
  r.Add("Noj9PsJrsa8", "wmemmove", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(std::wmemmove(reinterpret_cast<wchar_t*>(a[0]),
                                                    reinterpret_cast<const wchar_t*>(a[1]),
                                                    static_cast<size_t>(a[2])));
  });
  r.Add("Al8MZJh-4hM", "wmemset", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(std::wmemset(reinterpret_cast<wchar_t*>(a[0]),
                                                   static_cast<wchar_t>(a[1]),
                                                   static_cast<size_t>(a[2])));
  });

  // ── 原子 ──────────────────────────────────────────────────────────────────
  r.Add("iPBqs+YUUFw", "_Atomic_fetch_add_4", [](const uint64_t* a, unsigned) -> uint64_t {
    auto* p = reinterpret_cast<uint32_t*>(a[0]);
    if (!p) return 0;
    return static_cast<uint64_t>(__atomic_fetch_add(p, static_cast<uint32_t>(a[1]), __ATOMIC_SEQ_CST));
  });
  r.Add("2HnmKiLmV6s", "_Atomic_fetch_sub_4", [](const uint64_t* a, unsigned) -> uint64_t {
    auto* p = reinterpret_cast<uint32_t*>(a[0]);
    if (!p) return 0;
    return static_cast<uint64_t>(__atomic_fetch_sub(p, static_cast<uint32_t>(a[1]), __ATOMIC_SEQ_CST));
  });

  // ── 进程启动/退出 ─────────────────────────────────────────────────────────
  r.Add("8G2LB+A3rzg", "atexit", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[0]) return static_cast<uint64_t>(-1);
    std::atexit([] {});  // 宿主登记占位；guest 侧由 runtime 在退出时统一回调
    return 0;
  });
  r.Add("tsvEmnenz48", "__cxa_atexit", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("uMei1W9uyNo", "exit", [](const uint64_t* a, unsigned) -> uint64_t {
    std::fprintf(stderr, "[HLE] libc: exit(%d)\n", static_cast<int>(a[0]));
    std::fflush(nullptr);
    // 不真正退出宿主进程：runtime 会看到返回并终止 guest 主循环。
    return 0;
  });
  r.Add("XKRegsFpEpk", "catchReturnFromMain", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("bzQExy189ZI", "_init_env", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("zr094EQ39Ww", "__cxa_pure_virtual", [](const uint64_t*, unsigned) -> uint64_t {
    std::fprintf(stderr, "[HLE] libc: __cxa_pure_virtual（调用了纯虚函数）\n");
    return 0;
  });
  r.Add("3GPpjQdAMTw", "internal__cxa_guard_acquire", [](const uint64_t* a, unsigned) -> uint64_t {
    // guest 的 guard 变量是 8 字节：0=未初始化。这里用原子交换保证只初始化一次。
    auto* g = reinterpret_cast<uint64_t*>(a[0]);
    if (!g) return 0;
    uint64_t expected = 0;
    return __atomic_compare_exchange_n(g, &expected, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)
               ? 1
               : 0;
  });
  r.Add("9rAeANT2tyE", "internal__cxa_guard_release", [](const uint64_t* a, unsigned) -> uint64_t {
    if (auto* g = reinterpret_cast<uint64_t*>(a[0])) __atomic_store_n(g, 2, __ATOMIC_RELEASE);
    return 0;
  });

  // ── C++ ABI ───────────────────────────────────────────────────────────────
  r.Add("fJnpuVVBbKk", "_Znwm", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(::operator new(static_cast<size_t>(a[0]), std::nothrow));
  });
  r.Add("ryUxD-60bKM", "_ZnwmRKSt9nothrow_t", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(::operator new(static_cast<size_t>(a[0]), std::nothrow));
  });
  r.Add("hdm0YfMa7TQ", "_Znam", [](const uint64_t* a, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(::operator new[](static_cast<size_t>(a[0]), std::nothrow));
  });
  r.Add("z+P+xCnWLBk", "_ZdlPv", [](const uint64_t* a, unsigned) -> uint64_t {
    ::operator delete(reinterpret_cast<void*>(a[0]));
    return 0;
  });
  r.Add("MLWl90SFWNE", "_ZdaPv", [](const uint64_t* a, unsigned) -> uint64_t {
    ::operator delete[](reinterpret_cast<void*>(a[0]));
    return 0;
  });
  r.Add("NnNaWa16OvE", "_ZNSt11range_errorD1Ev", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("uBlwRfRb-CM", "_ZNSt13runtime_errorD1Ev", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("oe9tS0VztYk", "_ZNSt13runtime_errorD2Ev", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("N2f485TmJms", "_ZNSt8ios_base7failureD1Ev", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("P8F2oavZXtY", "_ZNSt8ios_baseD2Ev", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("hqi8yMOCmG0", "_ZNSt8_LocinfoC1EPKc", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("p6LrHjIQMdk", "_ZNSt8_LocinfoD1Ev", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("hEQ2Yi4PJXA", "_ZNSt6locale16_GetgloballocaleEv",
        [](const uint64_t*, unsigned) -> uint64_t {
          return reinterpret_cast<uint64_t>(g_locale_obj);
        });
  r.Add("QW2jL1J5rwY", "_ZNSt6locale5facet9_RegisterEv",
        [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  r.Add("V23qt24VPVs", "_ZSt17iostream_categoryv", [](const uint64_t*, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(g_iostream_category);
  });
  r.Add("eT2UsmTewbU", "_ZSt11_Xbad_allocv", [](const uint64_t*, unsigned) -> uint64_t {
    ReportCxxThrow("std::_Xbad_alloc");
    return 0;
  });
  r.Add("tQIo+GIPklo", "_ZSt14_Xlength_errorPKc", [](const uint64_t*, unsigned) -> uint64_t {
    ReportCxxThrow("std::_Xlength_error");
    return 0;
  });
  r.Add("ozMAr28BwSY", "_ZSt14_Xout_of_rangePKc", [](const uint64_t*, unsigned) -> uint64_t {
    ReportCxxThrow("std::_Xout_of_range");
    return 0;
  });
  r.Add("NU-T4QowTNA", "_ZSt18_Xinvalid_argumentPKc", [](const uint64_t*, unsigned) -> uint64_t {
    ReportCxxThrow("std::_Xinvalid_argument");
    return 0;
  });
  r.Add("vU9svJtEnWc", "_ZSt4setwi", [](const uint64_t* a, unsigned) -> uint64_t {
    return a[0];  // std::setw 返回宽度本身
  });
  r.Add("zlfEH8FmyUA", "_Stoul", [](const uint64_t* a, unsigned) -> uint64_t {
    return std::strtoul(reinterpret_cast<const char*>(a[0]), reinterpret_cast<char**>(a[1]),
                        static_cast<int>(a[2]));
  });
  r.Add("vYWK2Pz8vGE", "_ZSt7_FiopenPKcNSt5_IosbIiE9_OpenmodeEi",
        [](const uint64_t* a, unsigned) -> uint64_t {
          // (path, openmode, protection)：openmode 位含义与宿主不同，按读写意图粗映射。
          const uint32_t mode = AsU32(a[1]);
          const bool in = (mode & 0x8) != 0 || (mode & 0x10) != 0;   // in / out
          const bool app = (mode & 0x01) != 0;
          const char* m = app ? "ab" : (in ? "rb" : "wb");
          return reinterpret_cast<uint64_t>(
              std::fopen(DivaxFiosMapPath(ReadStr(a[0])).c_str(), m));
        });

  // ── 本地化表 ──────────────────────────────────────────────────────────────
  r.Add("sUP1hBaouOw", "_Getpctype", [](const uint64_t*, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(g_fake_ctype);
  });
  r.Add("1uJgoVq3bQU", "_Getptolower", [](const uint64_t*, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(g_fake_ctype);
  });
  r.Add("rcQCUr0EaRU", "_Getptoupper", [](const uint64_t*, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(g_fake_ctype);
  });

  return r.count();
}

}  // namespace divaft
