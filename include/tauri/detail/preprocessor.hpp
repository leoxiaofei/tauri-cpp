// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Preprocessor helpers shared by the public macros.
#pragma once

#define TAURI_PP_CAT_(a, b) a##b
#define TAURI_PP_CAT(a, b) TAURI_PP_CAT_(a, b)

#define TAURI_PP_NARG(...) \
  TAURI_PP_NARG_(__VA_ARGS__, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0)
#define TAURI_PP_NARG_(_1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _11, _12, _13, _14, _15, _16, N, \
                       ...)                                                                      \
  N

#define TAURI_PP_FOR_EACH(macro, ...) \
  TAURI_PP_CAT(TAURI_PP_APPLY_, TAURI_PP_NARG(__VA_ARGS__))(macro, __VA_ARGS__)

#define TAURI_PP_APPLY_1(m, a1) m(a1)
#define TAURI_PP_APPLY_2(m, a1, a2) m(a1) m(a2)
#define TAURI_PP_APPLY_3(m, a1, a2, a3) m(a1) m(a2) m(a3)
#define TAURI_PP_APPLY_4(m, a1, a2, a3, a4) m(a1) m(a2) m(a3) m(a4)
#define TAURI_PP_APPLY_5(m, a1, a2, a3, a4, a5) m(a1) m(a2) m(a3) m(a4) m(a5)
#define TAURI_PP_APPLY_6(m, a1, a2, a3, a4, a5, a6) m(a1) m(a2) m(a3) m(a4) m(a5) m(a6)
#define TAURI_PP_APPLY_7(m, a1, a2, a3, a4, a5, a6, a7) m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7)
#define TAURI_PP_APPLY_8(m, a1, a2, a3, a4, a5, a6, a7, a8) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8)
#define TAURI_PP_APPLY_9(m, a1, a2, a3, a4, a5, a6, a7, a8, a9) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9)
#define TAURI_PP_APPLY_10(m, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9) m(a10)
#define TAURI_PP_APPLY_11(m, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9) m(a10) m(a11)
#define TAURI_PP_APPLY_12(m, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9) m(a10) m(a11) m(a12)
#define TAURI_PP_APPLY_13(m, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9) m(a10) m(a11) m(a12) m(a13)
#define TAURI_PP_APPLY_14(m, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9) m(a10) m(a11) m(a12) m(a13) m(a14)
#define TAURI_PP_APPLY_15(m, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9) m(a10) m(a11) m(a12) m(a13) m(a14) m(a15)
#define TAURI_PP_APPLY_16(m, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15,    \
                          a16)                                                                    \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9) m(a10) m(a11) m(a12) m(a13) m(a14) m(a15) \
      m(a16)
