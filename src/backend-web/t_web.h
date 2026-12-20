// .t webpage backend — src/backend-web/t_web.h
//
// `aster build-t --web <file.t>... -o index.html`: transpile the
// webpage subset of a merged TProgram (entry class `: 网页`,
// multi-page hash routing over `: 页面` classes, @自定义组件
// custom components, code/@code embedded JS, @布局配置 component
// fields, 创建完毕 / 被单击 events, methods, variables,
// 如果/循环/返回, binary/unary expressions, component 内容
// read/write, 弹出提示 -> alert, 控制台输出 -> console.log)
// into one self-contained HTML file with inline JS. Anything
// outside the subset fails closed with a named error; nothing is
// silently dropped. Component/tag/property mapping follows the
// self-written stdlib-t-webpage declarations (API shape referenced
// from the 结绳 webpage library; no original implementation used).
#pragma once

#include <string>

#include "parser/t_frontend/t_ast.h"

namespace aster {

// Emit the single-file HTML document. Throws std::runtime_error
// ("build-t --web: ...") naming the unsupported shape.
std::string emitWebHtml(const TProgram& prog);

} // namespace aster
