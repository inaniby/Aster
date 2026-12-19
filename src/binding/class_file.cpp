// JVM class-file parsing (JVMS §4): constant pool (all tags), fields,
// methods, Code with exception/line tables, ConstantValue, Signature,
// Exceptions, SourceFile, InnerClasses, EnclosingMethod, and runtime
// visible/invisible annotations (incl. parameter annotations and
// annotation defaults) converted to the DEX annotation model.
// BootstrapMethods is kept for the D8 invokedynamic desugar.
// Modified UTF-8 is decoded to standard UTF-8 (surrogate pairs joined,
// the two-byte NUL becomes a real NUL).
#include "binding/binding_internal.h"

#include <cstring>
#include <iterator>

namespace aster::binding {
namespace {

struct Reader {
    const uint8_t* bytes;
    size_t size;
    // Origin as prefix + entry views (perf-energy7-
    // archive): the joined "<archive>!<entry>" string
    // is built only on the error path, never per class
    // on a successful parse. originEntry empty means
    // the prefix is the whole origin.
    std::string_view originPrefix;
    std::string_view originEntry;
    size_t pos = 0;

    std::string originText() const {
        if (originEntry.empty())
            return std::string(originPrefix);
        std::string out(originPrefix);
        out.push_back('!');
        out += originEntry;
        return out;
    }
    [[noreturn]] void fail(const std::string& msg) const {
        throw Error("binding: " + originText() + ": " + msg);
    }
    void need(size_t n) const {
        if (pos + n > size) fail("unexpected end of class file");
    }
    uint8_t u1() { need(1); return bytes[pos++]; }
    uint16_t u2() {
        need(2);
        uint16_t v = uint16_t((bytes[pos] << 8) | bytes[pos + 1]);
        pos += 2;
        return v;
    }
    uint32_t u4() {
        need(4);
        uint32_t v = (uint32_t(bytes[pos]) << 24) |
                     (uint32_t(bytes[pos + 1]) << 16) |
                     (uint32_t(bytes[pos + 2]) << 8) | bytes[pos + 3];
        pos += 4;
        return v;
    }
    void skip(size_t n) { need(n); pos += n; }
};

// Decode modified UTF-8 to standard UTF-8.
std::string decodeModifiedUtf8(const uint8_t* p, size_t n,
                               const Reader& reader) {
    // ASCII fast path: most constant-pool strings are plain
    // ASCII, where modified UTF-8 is byte-identical (a raw
    // NUL byte decodes to itself either way).
    bool ascii = true;
    size_t scan = 0;
    for (; scan + 8 <= n; scan += 8) {
        uint64_t w;
        std::memcpy(&w, p + scan, 8);
        if (w & 0x8080808080808080ull) { ascii = false; break; }
    }
    if (ascii)
        for (; scan < n; ++scan)
            if (p[scan] >= 0x80) { ascii = false; break; }
    if (ascii)
        return std::string(reinterpret_cast<const char*>(p), n);
    std::string out;
    out.reserve(n);
    auto appendUtf8 = [&](uint32_t cp) {
        if (cp < 0x80) {
            out += char(cp);
        } else if (cp < 0x800) {
            out += char(0xC0 | (cp >> 6));
            out += char(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += char(0xE0 | (cp >> 12));
            out += char(0x80 | ((cp >> 6) & 0x3F));
            out += char(0x80 | (cp & 0x3F));
        } else {
            out += char(0xF0 | (cp >> 18));
            out += char(0x80 | ((cp >> 12) & 0x3F));
            out += char(0x80 | ((cp >> 6) & 0x3F));
            out += char(0x80 | (cp & 0x3F));
        }
    };
    size_t i = 0;
    auto readUnit = [&]() -> uint32_t {
        if (i >= n) reader.fail("truncated UTF-8");
        uint8_t c = p[i];
        if (c < 0x80) { ++i; return c; }
        if ((c & 0xE0) == 0xC0) {
            if (i + 2 > n) reader.fail("truncated UTF-8");
            uint32_t v = ((c & 0x1F) << 6) | (p[i + 1] & 0x3F);
            i += 2;
            return v;
        }
        if ((c & 0xF0) == 0xE0) {
            if (i + 3 > n) reader.fail("truncated UTF-8");
            uint32_t v = ((c & 0x0F) << 12) | ((p[i + 1] & 0x3F) << 6) |
                         (p[i + 2] & 0x3F);
            i += 3;
            return v;
        }
        reader.fail("invalid modified UTF-8");
    };
    while (i < n) {
        uint32_t unit = readUnit();
        if (unit >= 0xD800 && unit <= 0xDBFF && i < n) {
            size_t save = i;
            uint32_t low = readUnit();
            if (low >= 0xDC00 && low <= 0xDFFF) {
                appendUtf8(0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00));
                continue;
            }
            i = save;
        }
        appendUtf8(unit);
    }
    return out;
}

struct Parser {
    Reader r;
    ClassFile cls;

    const Constant& constant(uint16_t index, const char* what) const {
        if (index == 0 || index >= cls.constants.size() ||
            cls.constants[index].tag == 0)
            r.fail(std::string("bad constant pool index for ") + what);
        return cls.constants[index];
    }
    // By reference into the constant pool (stable: the pool
    // is fully built before any lookup and never mutated
    // after): attribute-name comparisons and the many
    // name/descriptor assignments no longer copy first.
    const std::string& utf8(uint16_t index, const char* what) const {
        const Constant& c = constant(index, what);
        if (c.tag != 1) r.fail(std::string("expected Utf8 constant for ") + what);
        return c.utf8;
    }
    const std::string& className(uint16_t index, const char* what) const {
        const Constant& c = constant(index, what);
        if (c.tag != 7) r.fail(std::string("expected Class constant for ") + what);
        return utf8(c.a, what);
    }

    // Annotation element_value -> DexValue.
    dex::DexValue elementValue(int depth) {
        if (depth > 64) r.fail("annotation nesting too deep");
        uint8_t tag = r.u1();
        switch (tag) {
            case 'B': case 'C': case 'I': case 'S': case 'Z': {
                const Constant& c = constant(r.u2(), "annotation value");
                if (c.tag != 3) r.fail("annotation primitive is not an Integer constant");
                dex::DexValue::Kind kind =
                    tag == 'B' ? dex::DexValue::Kind::Byte :
                    tag == 'C' ? dex::DexValue::Kind::Char :
                    tag == 'S' ? dex::DexValue::Kind::Short :
                    tag == 'Z' ? dex::DexValue::Kind::Bool :
                                 dex::DexValue::Kind::Int;
                return dex::DexValue::integerValue(kind, int32_t(uint32_t(c.bits)));
            }
            case 'J': {
                const Constant& c = constant(r.u2(), "annotation value");
                if (c.tag != 5) r.fail("annotation long is not a Long constant");
                return dex::DexValue::integerValue(dex::DexValue::Kind::Long,
                                                   int64_t(c.bits));
            }
            case 'F': {
                const Constant& c = constant(r.u2(), "annotation value");
                if (c.tag != 4) r.fail("annotation float is not a Float constant");
                dex::DexValue v;
                v.kind = dex::DexValue::Kind::Float;
                v.bits = uint32_t(c.bits);
                return v;
            }
            case 'D': {
                const Constant& c = constant(r.u2(), "annotation value");
                if (c.tag != 6) r.fail("annotation double is not a Double constant");
                dex::DexValue v;
                v.kind = dex::DexValue::Kind::Double;
                v.bits = c.bits;
                return v;
            }
            case 's': {
                return dex::DexValue::string(utf8(r.u2(), "annotation string"));
            }
            case 'e': {
                const std::string& type = utf8(r.u2(), "annotation enum type");
                const std::string& name = utf8(r.u2(), "annotation enum name");
                dex::DexValue v;
                v.kind = dex::DexValue::Kind::Enum;
                v.owner = type;
                v.name = name;
                v.descriptor = type;
                return v;
            }
            case 'c': {
                // Class literal: descriptor, or "V" for void.
                return dex::DexValue::type(utf8(r.u2(), "annotation class"));
            }
            case '@': {
                dex::DexValue v;
                v.kind = dex::DexValue::Kind::Annotation;
                v.annotation = std::make_shared<dex::DexAnnotation>(
                    annotation(depth + 1));
                return v;
            }
            case '[': {
                uint16_t count = r.u2();
                dex::DexValue v;
                v.kind = dex::DexValue::Kind::Array;
                v.array.reserve(count);
                for (uint16_t i = 0; i < count; ++i)
                    v.array.push_back(elementValue(depth + 1));
                return v;
            }
            default:
                r.fail(std::string("unknown annotation element tag '") +
                       char(tag) + "'");
        }
    }

    dex::DexAnnotation annotation(int depth = 0) {
        dex::DexAnnotation ann;
        ann.type = utf8(r.u2(), "annotation type");
        uint16_t pairs = r.u2();
        ann.elements.reserve(pairs);
        for (uint16_t i = 0; i < pairs; ++i) {
            const std::string& name =
                utf8(r.u2(), "annotation element name");
            ann.elements.emplace_back(name, elementValue(depth));
        }
        return ann;
    }

    std::vector<dex::DexAnnotation> annotations(uint8_t visibility) {
        uint16_t count = r.u2();
        std::vector<dex::DexAnnotation> out;
        out.reserve(count);
        for (uint16_t i = 0; i < count; ++i) {
            dex::DexAnnotation ann = annotation();
            ann.visibility = visibility;
            out.push_back(std::move(ann));
        }
        return out;
    }

    // Iterate attributes; `handle(name, length)` consumes or skips.
    template <typename F>
    void attributes(F&& handle) {
        uint16_t count = r.u2();
        for (uint16_t i = 0; i < count; ++i) {
            const std::string& name = utf8(r.u2(), "attribute name");
            uint32_t length = r.u4();
            size_t start = r.pos;
            r.need(length);
            handle(name, length);
            if (r.pos > start + length)
                r.fail("attribute " + name + " overruns its length");
            r.pos = start + length;
        }
    }

    dex::DexValue constantValue(uint16_t index, const std::string& descriptor) {
        const Constant& c = constant(index, "ConstantValue");
        dex::DexValue v;
        if (descriptor == "Ljava/lang/String;") {
            if (c.tag != 8) r.fail("String ConstantValue is not a String constant");
            return dex::DexValue::string(utf8(c.a, "ConstantValue string"));
        }
        if (descriptor == "J") {
            if (c.tag != 5) r.fail("long ConstantValue is not a Long constant");
            return dex::DexValue::integerValue(dex::DexValue::Kind::Long,
                                               int64_t(c.bits));
        }
        if (descriptor == "F") {
            if (c.tag != 4) r.fail("float ConstantValue is not a Float constant");
            v.kind = dex::DexValue::Kind::Float;
            v.bits = uint32_t(c.bits);
            return v;
        }
        if (descriptor == "D") {
            if (c.tag != 6) r.fail("double ConstantValue is not a Double constant");
            v.kind = dex::DexValue::Kind::Double;
            v.bits = c.bits;
            return v;
        }
        if (c.tag != 3) r.fail("integral ConstantValue is not an Integer constant");
        int32_t value = int32_t(uint32_t(c.bits));
        dex::DexValue::Kind kind =
            descriptor == "Z" ? dex::DexValue::Kind::Bool :
            descriptor == "B" ? dex::DexValue::Kind::Byte :
            descriptor == "C" ? dex::DexValue::Kind::Char :
            descriptor == "S" ? dex::DexValue::Kind::Short :
                                dex::DexValue::Kind::Int;
        if (kind == dex::DexValue::Kind::Bool) value = value != 0 ? 1 : 0;
        return dex::DexValue::integerValue(kind, value);
    }

    MethodCode code() {
        MethodCode mc;
        mc.maxStack = r.u2();
        mc.maxLocals = r.u2();
        uint32_t codeLength = r.u4();
        r.need(codeLength);
        mc.bytes.assign(r.bytes + r.pos,
                        r.bytes + r.pos + codeLength);
        r.skip(codeLength);
        uint16_t exCount = r.u2();
        mc.exceptions.reserve(exCount);
        for (uint16_t i = 0; i < exCount; ++i) {
            CodeException ex;
            ex.startPc = r.u2();
            ex.endPc = r.u2();
            ex.handlerPc = r.u2();
            ex.catchType = r.u2();
            mc.exceptions.push_back(ex);
        }
        attributes([&](const std::string& name, uint32_t length) {
            if (name == "LineNumberTable") {
                uint16_t count = r.u2();
                mc.lineNumbers.reserve(count);
                for (uint16_t i = 0; i < count; ++i) {
                    uint16_t pc = r.u2();
                    uint16_t line = r.u2();
                    mc.lineNumbers.emplace_back(pc, line);
                }
            } else {
                r.skip(length);
            }
        });
        return mc;
    }

    void parse() {
        if (r.u4() != 0xCAFEBABEu) r.fail("bad class file magic");
        cls.minor = r.u2();
        cls.major = r.u2();
        if (cls.major < 45 || cls.major > 67)
            r.fail("unsupported class file version " +
                   std::to_string(cls.major) + "." +
                   std::to_string(cls.minor));
        uint16_t cpCount = r.u2();
        // resize, not assign(cpCount, Constant{}): assign
        // copy-assigns a Constant (string included) into
        // every pool slot of every class (2026-12-19
        // energy3).
        cls.constants.resize(cpCount);
        for (uint16_t i = 1; i < cpCount; ++i) {
            uint8_t tag = r.u1();
            Constant c;
            c.tag = tag;
            switch (tag) {
                case 1: {
                    uint16_t len = r.u2();
                    r.need(len);
                    c.utf8 = decodeModifiedUtf8(&r.bytes[r.pos], len, r);
                    r.skip(len);
                    break;
                }
                case 3: case 4:
                    c.bits = r.u4();
                    break;
                case 5: case 6: {
                    uint64_t hi = r.u4();
                    uint64_t lo = r.u4();
                    c.bits = (hi << 32) | lo;
                    cls.constants[i] = std::move(c);
                    ++i;  // long/double take two slots
                    if (i >= cpCount)
                        r.fail("two-slot constant at end of pool");
                    continue;
                }
                case 7: case 8: case 16: case 19: case 20:
                    c.a = r.u2();
                    break;
                case 9: case 10: case 11: case 12: case 17: case 18:
                    c.a = r.u2();
                    c.b = r.u2();
                    break;
                case 15:
                    c.a = r.u1();  // reference kind
                    c.b = r.u2();  // reference index
                    break;
                default:
                    r.fail("unknown constant pool tag " + std::to_string(tag));
            }
            cls.constants[i] = std::move(c);
        }
        cls.accessFlags = r.u2();
        cls.binaryName = className(r.u2(), "this class");
        uint16_t superIndex = r.u2();
        cls.superName = superIndex ? className(superIndex, "super class") : "";
        uint16_t ifaceCount = r.u2();
        cls.interfaces.reserve(ifaceCount);
        for (uint16_t i = 0; i < ifaceCount; ++i)
            cls.interfaces.push_back(className(r.u2(), "interface"));

        uint16_t fieldCount = r.u2();
        cls.fields.reserve(fieldCount);
        for (uint16_t i = 0; i < fieldCount; ++i) {
            ClassField field;
            field.accessFlags = r.u2();
            field.name = utf8(r.u2(), "field name");
            field.descriptor = utf8(r.u2(), "field descriptor");
            attributes([&](const std::string& name, uint32_t length) {
                if (name == "ConstantValue") {
                    field.constantValue =
                        constantValue(r.u2(), field.descriptor);
                } else if (name == "Signature") {
                    field.signature = utf8(r.u2(), "field signature");
                } else if (name == "RuntimeVisibleAnnotations") {
                    auto anns = annotations(1);
                    field.annotations.insert(field.annotations.end(),
                        std::make_move_iterator(anns.begin()),
                        std::make_move_iterator(anns.end()));
                } else if (name == "RuntimeInvisibleAnnotations") {
                    auto anns = annotations(0);
                    field.annotations.insert(field.annotations.end(),
                        std::make_move_iterator(anns.begin()),
                        std::make_move_iterator(anns.end()));
                } else if (name == "Synthetic") {
                    field.accessFlags |= 0x1000;
                } else {
                    r.skip(length);
                }
            });
            cls.fields.push_back(std::move(field));
        }

        uint16_t methodCount = r.u2();
        cls.methods.reserve(methodCount);
        for (uint16_t i = 0; i < methodCount; ++i) {
            ClassMethod method;
            method.accessFlags = r.u2();
            method.name = utf8(r.u2(), "method name");
            method.descriptor = utf8(r.u2(), "method descriptor");
            attributes([&](const std::string& name, uint32_t length) {
                if (name == "Code") {
                    method.code = code();
                } else if (name == "Exceptions") {
                    uint16_t count = r.u2();
                    method.exceptions.reserve(count);
                    for (uint16_t j = 0; j < count; ++j)
                        method.exceptions.push_back(
                            className(r.u2(), "throws type"));
                } else if (name == "Signature") {
                    method.signature = utf8(r.u2(), "method signature");
                } else if (name == "RuntimeVisibleAnnotations") {
                    auto anns = annotations(1);
                    method.annotations.insert(method.annotations.end(),
                        std::make_move_iterator(anns.begin()),
                        std::make_move_iterator(anns.end()));
                } else if (name == "RuntimeInvisibleAnnotations") {
                    auto anns = annotations(0);
                    method.annotations.insert(method.annotations.end(),
                        std::make_move_iterator(anns.begin()),
                        std::make_move_iterator(anns.end()));
                } else if (name == "RuntimeVisibleParameterAnnotations" ||
                           name == "RuntimeInvisibleParameterAnnotations") {
                    uint8_t visibility =
                        name == "RuntimeVisibleParameterAnnotations" ? 1 : 0;
                    uint8_t params = r.u1();
                    if (method.parameterAnnotations.size() < params)
                        method.parameterAnnotations.resize(params);
                    for (uint8_t p = 0; p < params; ++p) {
                        auto anns = annotations(visibility);
                        auto& dst = method.parameterAnnotations[p];
                        dst.insert(dst.end(),
                            std::make_move_iterator(anns.begin()),
                            std::make_move_iterator(anns.end()));
                    }
                } else if (name == "AnnotationDefault") {
                    method.annotationDefault = elementValue(0);
                } else if (name == "Synthetic") {
                    method.accessFlags |= 0x1000;
                } else {
                    r.skip(length);
                }
            });
            cls.methods.push_back(std::move(method));
        }

        attributes([&](const std::string& name, uint32_t length) {
            if (name == "SourceFile") {
                cls.sourceFile = utf8(r.u2(), "source file");
            } else if (name == "Signature") {
                cls.signature = utf8(r.u2(), "class signature");
            } else if (name == "InnerClasses") {
                uint16_t count = r.u2();
                cls.innerClasses.reserve(count);
                for (uint16_t i = 0; i < count; ++i) {
                    InnerClass inner;
                    uint16_t innerIndex = r.u2();
                    uint16_t outerIndex = r.u2();
                    uint16_t simpleIndex = r.u2();
                    inner.accessFlags = r.u2();
                    if (innerIndex) inner.innerName = className(innerIndex, "inner class");
                    if (outerIndex) inner.outerName = className(outerIndex, "outer class");
                    if (simpleIndex) inner.simpleName = utf8(simpleIndex, "inner class name");
                    cls.innerClasses.push_back(std::move(inner));
                }
            } else if (name == "EnclosingMethod") {
                cls.enclosingClass = className(r.u2(), "enclosing class");
                uint16_t natIndex = r.u2();
                if (natIndex) {
                    const Constant& nat = constant(natIndex, "enclosing method");
                    if (nat.tag != 12) r.fail("enclosing method is not a NameAndType");
                    cls.enclosingMethodName = utf8(nat.a, "enclosing method name");
                    cls.enclosingMethodDescriptor =
                        utf8(nat.b, "enclosing method descriptor");
                }
            } else if (name == "RuntimeVisibleAnnotations") {
                auto anns = annotations(1);
                cls.annotations.insert(cls.annotations.end(),
                    std::make_move_iterator(anns.begin()),
                    std::make_move_iterator(anns.end()));
            } else if (name == "RuntimeInvisibleAnnotations") {
                auto anns = annotations(0);
                cls.annotations.insert(cls.annotations.end(),
                    std::make_move_iterator(anns.begin()),
                    std::make_move_iterator(anns.end()));
            } else if (name == "BootstrapMethods") {
                uint16_t count = r.u2();
                cls.bootstrapMethods.reserve(count);
                for (uint16_t i = 0; i < count; ++i) {
                    BootstrapMethod bsm;
                    bsm.methodRef = r.u2();
                    uint16_t argCount = r.u2();
                    bsm.arguments.reserve(argCount);
                    for (uint16_t j = 0; j < argCount; ++j)
                        bsm.arguments.push_back(r.u2());
                    cls.bootstrapMethods.push_back(std::move(bsm));
                }
            } else if (name == "Synthetic") {
                cls.accessFlags |= 0x1000;
            } else {
                r.skip(length);
            }
        });
    }
};

}  // namespace

ClassFile parseClassFile(const uint8_t* data, size_t size,
                         const std::string& origin) {
    Parser parser{Reader{data, size, origin, {}}, ClassFile{}};
    parser.cls.origin = shareString(origin);
    detail::sha256RawInto(data, size,
                          parser.cls.sha256.data());
    parser.cls.hasSha256 = true;
    parser.parse();
    return std::move(parser.cls);
}

ClassFile parseClassFileEntry(
    const uint8_t* data, size_t size,
    const std::shared_ptr<const std::string>& originPrefix,
    const std::string& entryName) {
    Parser parser{Reader{data, size,
                         originPrefix
                             ? std::string_view(*originPrefix)
                             : std::string_view(),
                         entryName},
                  ClassFile{}};
    detail::sha256RawInto(data, size,
                          parser.cls.sha256.data());
    parser.cls.hasSha256 = true;
    parser.parse();
    ClassFile& cls = parser.cls;
    // Derived origin when the entry is the binary name
    // (the overwhelmingly common jar layout): the
    // shared prefix plus binaryName reconstructs the
    // exact origin text. Anything else keeps the full
    // joined text in its own shared allocation.
    if (entryName.size() == cls.binaryName.size() + 6 &&
        entryName.compare(0, cls.binaryName.size(),
                          cls.binaryName) == 0 &&
        entryName.compare(cls.binaryName.size(), 6,
                          ".class") == 0) {
        cls.origin = originPrefix;
        cls.originDerived = true;
    } else {
        cls.origin = shareString(
            (originPrefix ? *originPrefix : std::string()) +
            "!" + entryName);
        cls.originDerived = false;
    }
    return std::move(parser.cls);
}

ClassFile parseClassFile(const std::vector<uint8_t>& bytes,
                         const std::string& origin) {
    return parseClassFile(bytes.data(), bytes.size(), origin);
}

}  // namespace aster::binding
