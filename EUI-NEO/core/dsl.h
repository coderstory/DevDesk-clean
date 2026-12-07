#pragma once

// dsl 纯转发伞头：只 include 不定义，兼容既有「include core/dsl.h 拿全部」的消费方。
// 新增子头必须在此补一行 include。
// 依赖方向（单向，禁回指）：dsl_core ← dsl_builder_base ← dsl_ui ← 各家族头；
// 家族头（dsl_layout/dsl_loader/dsl_shapes/dsl_text/dsl_image.h）互相之间零依赖。

#include "core/dsl_core.h"
#include "core/dsl_builder_base.h"
#include "core/dsl_ui.h"
#include "core/dsl_layout.h"
#include "core/dsl_loader.h"
#include "core/dsl_shapes.h"
#include "core/dsl_text.h"
#include "core/dsl_image.h"
