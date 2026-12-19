// P4 backend-dex: descriptor/UTF-8 helpers, reference collection,
// countDexRefs and the multidex partitioner. The emitter
// (dex_emit.cpp) builds its tables from the same collection, so a
// counted reference set and an emitted one are identical by
// construction. Written from the DEX format specification; tiecc's
// backend-dex is a behavioural reference only (S4-AT-19 (a)).
#include "backend-dex/dex_emit.h"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "backend-dex/dex_internal.h"

namespace aster::dex {
namespace detail {
namespace {

constexpr uint32_t kAccStatic = 0x0008;
constexpr uint32_t kAccNative = 0x0100;
constexpr uint32_t kAccAbstract = 0x0400;

std::string quoted(const std::string& s) { return "'" + s + "'"; }

// Parse one type descriptor at pos; returns the descriptor text and
// advances pos past it.
std::string parseTypeAt(const std::string& desc, size_t& pos, bool allowVoid,
                        const std::string& what) {
    if (pos >= desc.size()) fail(what + ": truncated descriptor " + quoted(desc));
    size_t start = pos;
    char c = desc[pos];
    if (c == '[') {
        ++pos;
        parseTypeAt(desc, pos, false, what);
        return desc.substr(start, pos - start);
    }
    if (c == 'L') {
        size_t semi = desc.find(';', pos);
        if (semi == std::string::npos)
            fail(what + ": unterminated class descriptor " + quoted(desc));
        validateBinaryName(desc.substr(pos + 1, semi - pos - 1), what);
        pos = semi + 1;
        return desc.substr(start, pos - start);
    }
    if (std::string("ZBCSIJFD").find(c) != std::string::npos ||
        (c == 'V' && allowVoid)) {
        ++pos;
        return desc.substr(start, 1);
    }
    fail(what + ": bad type descriptor " + quoted(desc));
}

void validateMemberName(const std::string& name, bool method,
                        const std::string& what) {
    if (name.empty()) fail(what + ": empty member name");
    if (method && (name == "<init>" || name == "<clinit>")) return;
    for (char c : name) {
        if (c == '.' || c == ';' || c == '[' || c == '/' || c == '<' ||
            c == '>' || c == '\0')
            fail(what + ": bad member name " + quoted(name));
    }
    decodeUtf8(name, what);
}

}  // namespace

bool isPrimitiveDescriptor(const std::string& desc) {
    return desc.size() == 1 &&
           std::string("VZBCSIJFD").find(desc[0]) != std::string::npos;
}

bool isReferenceDescriptor(const std::string& desc) {
    return !desc.empty() && (desc[0] == 'L' || desc[0] == '[');
}

void validateTypeDescriptor(const std::string& desc, bool allowVoid,
                            const std::string& what) {
    size_t pos = 0;
    parseTypeAt(desc, pos, allowVoid, what);
    if (pos != desc.size())
        fail(what + ": trailing characters in descriptor " + quoted(desc));
}

void validateClassDescriptor(const std::string& desc,
                             const std::string& what) {
    if (desc.size() < 3 || desc.front() != 'L' || desc.back() != ';')
        fail(what + ": not a class descriptor " + quoted(desc));
    validateBinaryName(desc.substr(1, desc.size() - 2), what);
}

void validateBinaryName(const std::string& name, const std::string& what) {
    if (name.empty()) fail(what + ": empty binary name");
    if (name.front() == '/' || name.back() == '/')
        fail(what + ": bad binary name " + quoted(name));
    size_t segmentStart = 0;
    for (size_t i = 0; i <= name.size(); ++i) {
        if (i == name.size() || name[i] == '/') {
            if (i == segmentStart)
                fail(what + ": empty segment in binary name " + quoted(name));
            segmentStart = i + 1;
            continue;
        }
        char c = name[i];
        if (c == '.' || c == ';' || c == '[' || c == '\0')
            fail(what + ": bad binary name " + quoted(name));
    }
    decodeUtf8(name, what);
}

MethodDescriptor parseMethodDescriptor(const std::string& desc,
                                       const std::string& what) {
    if (desc.empty() || desc[0] != '(')
        fail(what + ": bad method descriptor " + quoted(desc));
    MethodDescriptor md;
    size_t pos = 1;
    while (pos < desc.size() && desc[pos] != ')')
        md.params.push_back(parseTypeAt(desc, pos, false, what));
    if (pos >= desc.size())
        fail(what + ": unterminated method descriptor " + quoted(desc));
    ++pos;  // ')'
    md.returnType = parseTypeAt(desc, pos, true, what);
    if (pos != desc.size())
        fail(what + ": trailing characters in method descriptor " +
             quoted(desc));
    return md;
}

char shortyChar(const std::string& desc) {
    if (isReferenceDescriptor(desc)) return 'L';
    return desc.empty() ? 'V' : desc[0];
}

std::string shortyOf(const MethodDescriptor& md) {
    std::string s(1, shortyChar(md.returnType));
    for (const std::string& p : md.params) s += shortyChar(p);
    return s;
}

std::string classDescriptorOf(const std::string& binaryName) {
    return "L" + binaryName + ";";
}

// ---- UTF-8 ----------------------------------------------------------

std::vector<uint32_t> decodeUtf8(const std::string& s,
                                 const std::string& what) {
    std::vector<uint32_t> out;
    size_t i = 0;
    while (i < s.size()) {
        uint8_t b = static_cast<uint8_t>(s[i]);
        uint32_t cp = 0;
        size_t len = 0;
        if (b < 0x80) {
            cp = b;
            len = 1;
        } else if ((b & 0xE0) == 0xC0) {
            cp = b & 0x1F;
            len = 2;
        } else if ((b & 0xF0) == 0xE0) {
            cp = b & 0x0F;
            len = 3;
        } else if ((b & 0xF8) == 0xF0) {
            cp = b & 0x07;
            len = 4;
        } else {
            fail(what + ": invalid UTF-8 lead byte");
        }
        if (i + len > s.size()) fail(what + ": truncated UTF-8 sequence");
        for (size_t k = 1; k < len; ++k) {
            uint8_t cb = static_cast<uint8_t>(s[i + k]);
            if ((cb & 0xC0) != 0x80)
                fail(what + ": invalid UTF-8 continuation byte");
            cp = (cp << 6) | (cb & 0x3F);
        }
        // Reject overlong forms, surrogates and out-of-range values.
        uint32_t minCp = len == 1 ? 0 : len == 2 ? 0x80 : len == 3 ? 0x800 : 0x10000;
        if (cp < minCp || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            fail(what + ": invalid UTF-8 code point");
        out.push_back(cp);
        i += len;
    }
    return out;
}

std::vector<uint16_t> utf16Units(const std::string& s,
                                 const std::string& what) {
    std::vector<uint16_t> out;
    for (uint32_t cp : decodeUtf8(s, what)) {
        if (cp < 0x10000) {
            out.push_back(static_cast<uint16_t>(cp));
        } else {
            cp -= 0x10000;
            out.push_back(static_cast<uint16_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<uint16_t>(0xDC00 + (cp & 0x3FF)));
        }
    }
    return out;
}

std::string encodeMutf8(const std::string& s, const std::string& what) {
    std::string out;
    auto put3 = [&out](uint32_t unit) {
        out += static_cast<char>(0xE0 | (unit >> 12));
        out += static_cast<char>(0x80 | ((unit >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (unit & 0x3F));
    };
    for (uint32_t cp : decodeUtf8(s, what)) {
        if (cp == 0) {
            out += static_cast<char>(0xC0);
            out += static_cast<char>(0x80);
        } else if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            put3(cp);
        } else {
            cp -= 0x10000;
            put3(0xD800 + (cp >> 10));
            put3(0xDC00 + (cp & 0x3FF));
        }
    }
    return out;
}

// ---- reference collection -------------------------------------------
namespace {

struct Collector {
    ClassRefs refs;

    void addType(const std::string& desc) {
        refs.types.insert(desc);
        refs.strings.insert(desc);
    }
    void addProto(const MethodDescriptor& md) {
        ProtoKey key{md.returnType, md.params};
        refs.protos.insert(key);
        refs.strings.insert(shortyOf(md));
        addType(md.returnType == "V" ? std::string("V") : md.returnType);
        for (const std::string& p : md.params) addType(p);
    }
    void addFieldRef(const std::string& owner, const std::string& name,
                     const std::string& type) {
        refs.fields.insert(FieldKey{owner, name, type});
        addType(owner);
        addType(type);
        refs.strings.insert(name);
    }
    void addMethodRef(const std::string& owner, const std::string& name,
                      const std::string& descriptor,
                      const std::string& what) {
        refs.methods.insert(MethodKey{owner, name, descriptor});
        addType(owner);
        refs.strings.insert(name);
        addProto(parseMethodDescriptor(descriptor, what));
    }

    // context: "annotation" values may not hold Field/Method kinds;
    // static field values are checked against the field type by the
    // caller and may not hold Field/Method/Annotation kinds.
    void collectValue(const DexValue& v, const std::string& what,
                      bool annotationContext, int depth) {
        if (depth > 32) fail(what + ": value nested too deeply");
        using Kind = DexValue::Kind;
        switch (v.kind) {
            case Kind::Null:
                // VALUE_NULL is a valid encoded value; d8 emits it for
                // the InnerClass name of anonymous classes.
                break;
            case Kind::Bool:
                if (v.integer != 0 && v.integer != 1)
                    fail(what + ": boolean value out of range");
                break;
            case Kind::Byte:
                if (v.integer < -128 || v.integer > 127)
                    fail(what + ": byte value out of range");
                break;
            case Kind::Short:
                if (v.integer < -32768 || v.integer > 32767)
                    fail(what + ": short value out of range");
                break;
            case Kind::Char:
                if (v.integer < 0 || v.integer > 0xFFFF)
                    fail(what + ": char value out of range");
                break;
            case Kind::Int:
                if (v.integer < INT32_MIN || v.integer > INT32_MAX)
                    fail(what + ": int value out of range");
                break;
            case Kind::Long:
            case Kind::Float:
            case Kind::Double:
                break;
            case Kind::String:
                decodeUtf8(v.text, what);
                refs.strings.insert(v.text);
                break;
            case Kind::Type:
                // Annotation class literals may name void (V).
                validateTypeDescriptor(v.text, annotationContext, what);
                addType(v.text);
                break;
            case Kind::Field:
            case Kind::Enum:
                validateClassDescriptor(v.owner, what);
                validateMemberName(v.name, false, what);
                validateTypeDescriptor(v.descriptor, false, what);
                // VALUE_FIELD is valid in system annotations.
                addFieldRef(v.owner, v.name, v.descriptor);
                break;
            case Kind::Method:
                validateClassDescriptor(v.owner, what);
                validateMemberName(v.name, true, what);
                // VALUE_METHOD is valid in system annotations
                // (EnclosingMethod).
                addMethodRef(v.owner, v.name, v.descriptor, what);
                break;
            case Kind::Array:
                for (const DexValue& e : v.array)
                    collectValue(e, what, annotationContext, depth + 1);
                break;
            case Kind::Annotation:
                if (!v.annotation)
                    fail(what + ": annotation value without annotation");
                collectAnnotation(*v.annotation, what, depth + 1);
                break;
        }
    }

    void collectAnnotation(const DexAnnotation& ann, const std::string& what,
                           int depth) {
        if (depth > 32) fail(what + ": annotation nested too deeply");
        if (ann.visibility > 2)
            fail(what + ": annotation visibility out of range");
        validateClassDescriptor(ann.type, what);
        addType(ann.type);
        std::set<std::string> names;
        for (const auto& element : ann.elements) {
            validateMemberName(element.first, false, what);
            if (!names.insert(element.first).second)
                fail(what + ": duplicate annotation element " +
                     quoted(element.first));
            refs.strings.insert(element.first);
            collectValue(element.second, what + " annotation " + ann.type + "." + element.first, true, depth + 1);
        }
    }

    void collectAnnotations(const std::vector<DexAnnotation>& anns,
                            const std::string& what) {
        std::set<std::string> types;
        for (const DexAnnotation& ann : anns) {
            if (!types.insert(ann.type).second)
                fail(what + ": duplicate annotation " + quoted(ann.type));
            collectAnnotation(ann, what, 0);
        }
    }
};

void checkStaticValueType(const DexField& field, const std::string& what) {
    const DexValue& v = *field.constantValue;
    using Kind = DexValue::Kind;
    const std::string& t = field.type;
    auto mismatch = [&]() {
        fail(what + ": constant value kind does not match field type " +
             quoted(t));
    };
    if (t == "Z") { if (v.kind != Kind::Bool) mismatch(); }
    else if (t == "B") { if (v.kind != Kind::Byte) mismatch(); }
    else if (t == "S") { if (v.kind != Kind::Short) mismatch(); }
    else if (t == "C") { if (v.kind != Kind::Char) mismatch(); }
    else if (t == "I") { if (v.kind != Kind::Int) mismatch(); }
    else if (t == "J") { if (v.kind != Kind::Long) mismatch(); }
    else if (t == "F") { if (v.kind != Kind::Float) mismatch(); }
    else if (t == "D") { if (v.kind != Kind::Double) mismatch(); }
    else if (v.kind == Kind::Null) { /* any reference type */ }
    else if (v.kind == Kind::String) {
        if (t != "Ljava/lang/String;") mismatch();
    } else if (v.kind == Kind::Type) {
        if (t != "Ljava/lang/Class;") mismatch();
    } else if (v.kind == Kind::Enum) {
        if (v.owner != t) mismatch();
    } else if (v.kind == Kind::Array) {
        if (t.empty() || t[0] != '[') mismatch();
    } else {
        mismatch();
    }
}

}  // namespace

ClassRefs collectClassRefs(const DexClass& cls) {
    const std::string what = "class " + quoted(cls.binaryName);
    validateBinaryName(cls.binaryName, "class");
    Collector c;
    const std::string selfDesc = classDescriptorOf(cls.binaryName);
    c.addType(selfDesc);

    if (cls.superName.empty()) {
        if (cls.binaryName != "java/lang/Object")
            fail(what + ": empty superclass (only java/lang/Object may "
                        "have none)");
    } else {
        validateBinaryName(cls.superName, what + " superclass");
        if (cls.superName == cls.binaryName)
            fail(what + ": class is its own superclass");
        c.addType(classDescriptorOf(cls.superName));
    }
    std::set<std::string> seenInterfaces;
    for (const std::string& iface : cls.interfaces) {
        validateBinaryName(iface, what + " interface");
        if (iface == cls.binaryName)
            fail(what + ": class implements itself");
        if (!seenInterfaces.insert(iface).second)
            fail(what + ": duplicate interface " + quoted(iface));
        c.addType(classDescriptorOf(iface));
    }
    if (!cls.sourceFile.empty()) {
        decodeUtf8(cls.sourceFile, what + " source file");
        c.refs.strings.insert(cls.sourceFile);
    }
    c.collectAnnotations(cls.annotations, what);
    // Method annotation defaults are emitted as one synthesized
    // system annotation on the class (AnnotationDefault); collect its
    // type here so counted and emitted tables agree.
    bool hasAnnotationDefault = false;
    for (const DexMethod& method : cls.methods)
        if (method.annotationDefault) hasAnnotationDefault = true;
    if (hasAnnotationDefault) {
        for (const DexAnnotation& ann : cls.annotations)
            if (ann.type == "Ldalvik/annotation/AnnotationDefault;")
                fail(what + ": AnnotationDefault annotation present "
                            "alongside method annotation defaults");
        c.addType("Ldalvik/annotation/AnnotationDefault;");
    }

    std::set<std::pair<std::string, std::string>> seenFields;
    for (const DexField& field : cls.fields) {
        const std::string fwhat = what + " field " + quoted(field.name);
        validateMemberName(field.name, false, fwhat);
        validateTypeDescriptor(field.type, false, fwhat);
        if (!seenFields.insert({field.name, field.type}).second)
            fail(fwhat + ": duplicate field");
        c.addFieldRef(selfDesc, field.name, field.type);
        if (field.constantValue) {
            if (!(field.accessFlags & kAccStatic))
                fail(fwhat + ": constant value on a non-static field");
            checkStaticValueType(field, fwhat);
            c.collectValue(*field.constantValue, fwhat, false, 0);
        }
        c.collectAnnotations(field.annotations, fwhat);
    }

    std::set<std::pair<std::string, std::string>> seenMethods;
    for (const DexMethod& method : cls.methods) {
        const std::string mwhat = what + " method " + quoted(method.name);
        validateMemberName(method.name, true, mwhat);
        MethodDescriptor md = parseMethodDescriptor(method.descriptor, mwhat);
        if ((method.name == "<init>" || method.name == "<clinit>") &&
            md.returnType != "V")
            fail(mwhat + ": constructor must return void");
        if (method.name == "<clinit>" &&
            !(method.accessFlags & kAccStatic))
            fail(mwhat + ": <clinit> must be static");
        if (!seenMethods.insert({method.name, method.descriptor}).second)
            fail(mwhat + ": duplicate method");
        c.addMethodRef(selfDesc, method.name, method.descriptor, mwhat);

        const bool noCode = (method.accessFlags & (kAccNative | kAccAbstract)) != 0;
        if (noCode) {
            if (!method.code.empty() || !method.fixups.empty() ||
                !method.tries.empty() || !method.debugPositions.empty())
                fail(mwhat + ": native/abstract method carries code");
        } else {
            if (method.code.empty())
                fail(mwhat + ": concrete method has no code");
            uint32_t insWords = (method.accessFlags & kAccStatic) ? 0 : 1;
            for (const std::string& p : md.params)
                insWords += (p == "J" || p == "D") ? 2 : 1;
            if (method.insSize != insWords)
                fail(mwhat + ": insSize " + std::to_string(method.insSize) +
                     " does not match descriptor (" +
                     std::to_string(insWords) + " words)");
            if (method.registersSize < method.insSize)
                fail(mwhat + ": registersSize smaller than insSize");
            if (method.outsSize > method.registersSize)
                fail(mwhat + ": outsSize larger than registersSize");
        }

        std::set<uint32_t> fixupOffsets;
        for (const DexRefFixup& fixup : method.fixups) {
            if (fixup.codeUnitOffset >= method.code.size())
                fail(mwhat + ": fixup offset past end of code");
            if (!fixupOffsets.insert(fixup.codeUnitOffset).second)
                fail(mwhat + ": duplicate fixup offset");
            switch (fixup.kind) {
                case DexRefFixup::Kind::String:
                    decodeUtf8(fixup.name, mwhat + " string constant");
                    c.refs.strings.insert(fixup.name);
                    break;
                case DexRefFixup::Kind::Type:
                    validateTypeDescriptor(fixup.descriptor, false, mwhat);
                    c.addType(fixup.descriptor);
                    break;
                case DexRefFixup::Kind::Field:
                    validateClassDescriptor(fixup.owner, mwhat);
                    validateMemberName(fixup.name, false, mwhat);
                    validateTypeDescriptor(fixup.descriptor, false, mwhat);
                    c.addFieldRef(fixup.owner, fixup.name, fixup.descriptor);
                    break;
                case DexRefFixup::Kind::Method:
                    // Method refs may name an array type as the
                    // defining class (DEX method_id class_idx is a
                    // type_idx; [LKind;.clone() is the enum
                    // values() shape javac emits).
                    validateTypeDescriptor(fixup.owner, false, mwhat);
                    if (!isReferenceDescriptor(fixup.owner))
                        fail(mwhat + ": method owner is not a "
                                     "reference type " +
                             quoted(fixup.owner));
                    validateMemberName(fixup.name, true, mwhat);
                    c.addMethodRef(fixup.owner, fixup.name,
                                   fixup.descriptor, mwhat);
                    break;
            }
        }

        std::vector<const DexTry*> sortedTries;
        for (const DexTry& t : method.tries) sortedTries.push_back(&t);
        std::sort(sortedTries.begin(), sortedTries.end(),
                  [](const DexTry* a, const DexTry* b) {
                      return a->startAddress < b->startAddress;
                  });
        uint32_t coveredUntil = 0;
        for (const DexTry* t : sortedTries) {
            if (t->startAddress >= t->endAddress ||
                t->endAddress > method.code.size())
                fail(mwhat + ": try range out of bounds");
            // Overlapping/nested ranges are normalized into disjoint
            // segments by the emitter (JVM exception tables nest).
            coveredUntil = std::max(coveredUntil, t->endAddress);
            if (t->handlers.empty() && !t->catchAllAddress)
                fail(mwhat + ": try with no handler");
            std::set<std::string> handlerTypes;
            for (const auto& handler : t->handlers) {
                validateClassDescriptor(handler.first, mwhat + " handler");
                if (!handlerTypes.insert(handler.first).second)
                    fail(mwhat + ": duplicate handler type");
                if (handler.second >= method.code.size())
                    fail(mwhat + ": handler address past end of code");
                c.addType(handler.first);
            }
            if (t->catchAllAddress &&
                *t->catchAllAddress >= method.code.size())
                fail(mwhat + ": catch-all address past end of code");
        }

        uint32_t lastAddr = 0;
        bool firstPos = true;
        for (const auto& pos : method.debugPositions) {
            if (pos.first >= method.code.size())
                fail(mwhat + ": debug position past end of code");
            if (pos.second == 0)
                fail(mwhat + ": debug line must be at least 1");
            if (!firstPos && pos.first <= lastAddr)
                fail(mwhat + ": debug positions not ascending");
            firstPos = false;
            lastAddr = pos.first;
        }

        c.collectAnnotations(method.annotations, mwhat);
        if (!method.parameterAnnotations.empty()) {
            if (method.parameterAnnotations.size() != md.params.size())
                fail(mwhat + ": parameterAnnotations size does not match "
                             "parameter count");
            for (const auto& paramAnns : method.parameterAnnotations)
                c.collectAnnotations(paramAnns, mwhat + " parameter");
        }
        if (method.annotationDefault)
            c.collectValue(*method.annotationDefault,
                           mwhat + " annotation default", true, 0);
    }
    return std::move(c.refs);
}

void validateClassSet(const std::vector<DexClass>& classes) {
    std::unordered_set<std::string_view> names;
    names.reserve(classes.size());
    for (const DexClass& cls : classes) {
        if (!names.insert(cls.binaryName).second)
            fail("duplicate class " + quoted(cls.binaryName));
    }
}

uint32_t RefTables::stringIdx(const std::string& s) const {
    auto it = stringIndex.find(s);
    if (it == stringIndex.end()) fail("internal: uncollected string");
    return it->second;
}
uint32_t RefTables::typeIdx(const std::string& desc) const {
    auto it = typeIndex.find(desc);
    if (it == typeIndex.end()) fail("internal: uncollected type " + desc);
    return it->second;
}
uint32_t RefTables::protoIdx(const ProtoKey& p) const {
    auto it = protoIndex.find(p);
    if (it == protoIndex.end()) fail("internal: uncollected proto");
    return it->second;
}
uint32_t RefTables::fieldIdx(const FieldKey& f) const {
    auto it = fieldIndex.find(f);
    if (it == fieldIndex.end()) fail("internal: uncollected field");
    return it->second;
}
uint32_t RefTables::methodIdx(const MethodKey& m) const {
    auto it = methodIndex.find(m);
    if (it == methodIndex.end()) fail("internal: uncollected method");
    return it->second;
}

RefTables buildRefTables(const std::vector<DexClass>& classes,
                         std::vector<size_t>* classOrder) {
    validateClassSet(classes);
    ClassRefs all;
    for (const DexClass& cls : classes) {
        ClassRefs refs = collectClassRefs(cls);
        all.strings.insert(refs.strings.begin(), refs.strings.end());
        all.types.insert(refs.types.begin(), refs.types.end());
        all.protos.insert(refs.protos.begin(), refs.protos.end());
        all.fields.insert(refs.fields.begin(), refs.fields.end());
        all.methods.insert(refs.methods.begin(), refs.methods.end());
    }
    RefTables tables;
    // Strings sort by UTF-16 code units (DEX规范), not by UTF-8 bytes.
    std::map<std::string, std::vector<uint16_t>> utf16Keys;
    for (const std::string& s : all.strings)
        utf16Keys.emplace(s, utf16Units(s, "string table"));
    tables.strings.assign(all.strings.begin(), all.strings.end());
    std::sort(tables.strings.begin(), tables.strings.end(),
              [&utf16Keys](const std::string& a, const std::string& b) {
                  return utf16Keys[a] < utf16Keys[b];
              });
    for (size_t i = 0; i < tables.strings.size(); ++i)
        tables.stringIndex[tables.strings[i]] = static_cast<uint32_t>(i);

    tables.types.assign(all.types.begin(), all.types.end());
    std::sort(tables.types.begin(), tables.types.end(),
              [&tables](const std::string& a, const std::string& b) {
                  return tables.stringIdx(a) < tables.stringIdx(b);
              });
    for (size_t i = 0; i < tables.types.size(); ++i)
        tables.typeIndex[tables.types[i]] = static_cast<uint32_t>(i);

    tables.protos.assign(all.protos.begin(), all.protos.end());
    std::sort(tables.protos.begin(), tables.protos.end(),
              [&tables](const ProtoKey& a, const ProtoKey& b) {
                  uint32_t ra = tables.typeIdx(a.returnType);
                  uint32_t rb = tables.typeIdx(b.returnType);
                  if (ra != rb) return ra < rb;
                  size_t n = std::min(a.params.size(), b.params.size());
                  for (size_t i = 0; i < n; ++i) {
                      uint32_t pa = tables.typeIdx(a.params[i]);
                      uint32_t pb = tables.typeIdx(b.params[i]);
                      if (pa != pb) return pa < pb;
                  }
                  return a.params.size() < b.params.size();
              });
    for (size_t i = 0; i < tables.protos.size(); ++i)
        tables.protoIndex[tables.protos[i]] = static_cast<uint32_t>(i);

    tables.fields.assign(all.fields.begin(), all.fields.end());
    std::sort(tables.fields.begin(), tables.fields.end(),
              [&tables](const FieldKey& a, const FieldKey& b) {
                  uint32_t ca = tables.typeIdx(a.owner);
                  uint32_t cb = tables.typeIdx(b.owner);
                  if (ca != cb) return ca < cb;
                  uint32_t na = tables.stringIdx(a.name);
                  uint32_t nb = tables.stringIdx(b.name);
                  if (na != nb) return na < nb;
                  return tables.typeIdx(a.descriptor) <
                         tables.typeIdx(b.descriptor);
              });
    for (size_t i = 0; i < tables.fields.size(); ++i)
        tables.fieldIndex[tables.fields[i]] = static_cast<uint32_t>(i);

    tables.methods.assign(all.methods.begin(), all.methods.end());
    std::sort(tables.methods.begin(), tables.methods.end(),
              [&tables](const MethodKey& a, const MethodKey& b) {
                  uint32_t ca = tables.typeIdx(a.owner);
                  uint32_t cb = tables.typeIdx(b.owner);
                  if (ca != cb) return ca < cb;
                  uint32_t na = tables.stringIdx(a.name);
                  uint32_t nb = tables.stringIdx(b.name);
                  if (na != nb) return na < nb;
                  ProtoKey pa = [&] {
                      MethodDescriptor md =
                          parseMethodDescriptor(a.descriptor, "method");
                      return ProtoKey{md.returnType, md.params};
                  }();
                  ProtoKey pb = [&] {
                      MethodDescriptor md =
                          parseMethodDescriptor(b.descriptor, "method");
                      return ProtoKey{md.returnType, md.params};
                  }();
                  return tables.protoIdx(pa) < tables.protoIdx(pb);
              });
    for (size_t i = 0; i < tables.methods.size(); ++i)
        tables.methodIndex[tables.methods[i]] = static_cast<uint32_t>(i);

    if (classOrder) {
        // class_defs order: a superclass or implemented interface
        // defined in the same dex must precede the class (DEX
        // class definition ordering; dexdump rejects violations).
        // class_defs are not sorted by class_idx -- an anonymous
        // class Outer$1 implementing Outer$Greeter sorts before
        // its interface by descriptor, so topological order with
        // a type-index tie-break is the only correct order.
        std::map<std::string, size_t> byBinary;
        for (size_t i = 0; i < classes.size(); ++i)
            byBinary[classes[i].binaryName] = i;
        std::vector<size_t> remaining(classes.size());
        for (size_t i = 0; i < classes.size(); ++i) remaining[i] = i;
        std::set<size_t> placed;
        classOrder->clear();
        auto typeIdxOf = [&](size_t i) {
            return tables.typeIdx(
                classDescriptorOf(classes[i].binaryName));
        };
        while (!remaining.empty()) {
            size_t best = remaining.size();
            for (size_t k = 0; k < remaining.size(); ++k) {
                size_t i = remaining[k];
                bool ready = true;
                auto depReady = [&](const std::string& dep) {
                    auto it = byBinary.find(dep);
                    return it == byBinary.end() ||
                           placed.count(it->second);
                };
                if (!classes[i].superName.empty() &&
                    !depReady(classes[i].superName))
                    ready = false;
                for (const std::string& iface : classes[i].interfaces)
                    if (!depReady(iface)) ready = false;
                if (!ready) continue;
                if (best == remaining.size() ||
                    typeIdxOf(i) < typeIdxOf(remaining[best]))
                    best = k;
            }
            if (best == remaining.size()) {
                // Inheritance cycle: emit the rest in type order;
                // the verifier reports the ordering violation.
                std::sort(remaining.begin(), remaining.end(),
                          [&](size_t a, size_t b) {
                              return typeIdxOf(a) < typeIdxOf(b);
                          });
                for (size_t i : remaining) classOrder->push_back(i);
                break;
            }
            placed.insert(remaining[best]);
            classOrder->push_back(remaining[best]);
            remaining.erase(remaining.begin() +
                            static_cast<long>(best));
        }
    }
    return tables;
}

}  // namespace detail

DexRefCounts countDexRefs(const std::vector<DexClass>& classes) {
    detail::RefTables tables = detail::buildRefTables(classes, nullptr);
    DexRefCounts counts;
    counts.strings = static_cast<uint32_t>(tables.strings.size());
    counts.types = static_cast<uint32_t>(tables.types.size());
    counts.protos = static_cast<uint32_t>(tables.protos.size());
    counts.fields = static_cast<uint32_t>(tables.fields.size());
    counts.methods = static_cast<uint32_t>(tables.methods.size());
    counts.classes = static_cast<uint32_t>(classes.size());
    return counts;
}

namespace {

bool refsFit(const detail::ClassRefs& group, const detail::ClassRefs& add,
             uint32_t maxRefs) {
    auto added = [](const auto& groupSet, const auto& addSet) {
        size_t n = 0;
        for (const auto& item : addSet)
            if (groupSet.find(item) == groupSet.end()) ++n;
        return n;
    };
    // Strings are not capped: string indices are u32 in the tables and
    // const-string/jumbo reaches any string from code.
    return group.types.size() + added(group.types, add.types) <= maxRefs &&
           group.protos.size() + added(group.protos, add.protos) <= maxRefs &&
           group.fields.size() + added(group.fields, add.fields) <= maxRefs &&
           group.methods.size() + added(group.methods, add.methods) <= maxRefs;
}

void mergeRefs(detail::ClassRefs& group, const detail::ClassRefs& add) {
    group.strings.insert(add.strings.begin(), add.strings.end());
    group.types.insert(add.types.begin(), add.types.end());
    group.protos.insert(add.protos.begin(), add.protos.end());
    group.fields.insert(add.fields.begin(), add.fields.end());
    group.methods.insert(add.methods.begin(), add.methods.end());
}

bool aloneExceeds(const detail::ClassRefs& refs, uint32_t maxRefs) {
    return refs.types.size() > maxRefs || refs.protos.size() > maxRefs ||
           refs.fields.size() > maxRefs || refs.methods.size() > maxRefs;
}

}  // namespace

std::vector<std::vector<DexClass>> partitionDexClasses(
    const std::vector<DexClass>& classes,
    const std::vector<std::string>& mainClassNames, uint32_t maxRefs) {
    if (maxRefs == 0 || maxRefs > 65535)
        detail::fail("maxRefs " + std::to_string(maxRefs) +
                     " out of range (1..65535)");
    detail::validateClassSet(classes);
    if (classes.empty()) {
        if (!mainClassNames.empty())
            detail::fail("main class '" + mainClassNames.front() +
                         "' not in class set");
        return {};
    }

    std::vector<detail::ClassRefs> perClass;
    perClass.reserve(classes.size());
    for (const DexClass& cls : classes) {
        perClass.push_back(detail::collectClassRefs(cls));
        if (aloneExceeds(perClass.back(), maxRefs))
            detail::fail("class '" + cls.binaryName +
                         "' alone exceeds the per-dex reference limit " +
                         std::to_string(maxRefs));
    }

    std::set<std::string> mainNames(mainClassNames.begin(),
                                    mainClassNames.end());
    std::set<std::string> present;
    for (const DexClass& cls : classes) present.insert(cls.binaryName);
    for (const std::string& name : mainNames)
        if (!present.count(name))
            detail::fail("main class '" + name + "' not in class set");

    struct Group {
        std::vector<DexClass> classes;
        detail::ClassRefs refs;
    };
    std::vector<Group> groups(1);
    // Forced main set first, in input order.
    for (size_t i = 0; i < classes.size(); ++i) {
        if (!mainNames.count(classes[i].binaryName)) continue;
        if (!refsFit(groups[0].refs, perClass[i], maxRefs))
            detail::fail("main dex class set exceeds the per-dex "
                         "reference limit " +
                         std::to_string(maxRefs));
        mergeRefs(groups[0].refs, perClass[i]);
        groups[0].classes.push_back(classes[i]);
    }
    // Remaining classes in input order, sequential fill.
    for (size_t i = 0; i < classes.size(); ++i) {
        if (mainNames.count(classes[i].binaryName)) continue;
        if (!refsFit(groups.back().refs, perClass[i], maxRefs))
            groups.emplace_back();
        mergeRefs(groups.back().refs, perClass[i]);
        groups.back().classes.push_back(classes[i]);
    }

    std::vector<std::vector<DexClass>> result;
    for (Group& group : groups) result.push_back(std::move(group.classes));
    return result;
}

namespace {

// Energy (2026-12-19): the prune passes indexed every class /
// member with std::map<std::string, ...> -- a node allocation
// plus a key copy per entry, rebuilt on every cold/change
// build over ~2.4k classes / ~30k members. The indexes below
// key by string_view into the caller's class set (alive for
// the whole call) in flat hash tables; iteration order of an
// index is never observed, so results are unchanged.
struct ViewHash {
    size_t operator()(std::string_view v) const noexcept {
        return static_cast<size_t>(flatStrHash(v));
    }
};
using ByBinary = FlatStrMap<size_t>;
ByBinary indexByBinary(const std::vector<DexClass>& classes) {
    ByBinary byBinary;
    byBinary.reserve(classes.size());
    for (size_t i = 0; i < classes.size(); ++i)
        byBinary.insertOrAssign(classes[i].binaryName, i);
    return byBinary;
}
// Reflection name forms (dotted Class.forName / slash FindClass
// / L<binary>; descriptor) resolved by transforming the query
// instead of materialising three owned keys per class. Binary
// names contain no '.' or ';', so the forms cannot collide
// across classes; a dotted query containing '/' is not a name
// form and never matches, exactly as the materialised table.
size_t findNameForm(const ByBinary& byBinary, std::string_view s) {
    if (const size_t* hit = byBinary.find(s)) return *hit;
    if (s.size() >= 3 && s.front() == 'L' && s.back() == ';') {
        if (const size_t* hit =
                byBinary.find(s.substr(1, s.size() - 2)))
            return *hit;
    }
    if (s.find('.') != std::string_view::npos &&
        s.find('/') == std::string_view::npos) {
        std::string binary(s);
        for (char& c : binary)
            if (c == '.') c = '/';
        if (const size_t* hit = byBinary.find(binary)) return *hit;
    }
    return static_cast<size_t>(-1);
}
struct MemberViewKey {
    std::string_view owner, name, descriptor;
    bool operator==(const MemberViewKey& o) const {
        return owner == o.owner && name == o.name &&
               descriptor == o.descriptor;
    }
};
struct MemberViewHash {
    size_t operator()(const MemberViewKey& k) const noexcept {
        ViewHash h;
        size_t a = h(k.owner), b = h(k.name), c = h(k.descriptor);
        return a ^ (b + 0x9e3779b97f4a7c15ull + (a << 6) + (a >> 2)) ^
               (c + 0x9e3779b97f4a7c15ull + (b << 6) + (b >> 2));
    }
};
// Keep-reason without building the string on every edge: the
// reason text is materialised only for a newly kept class.
struct Why {
    std::string_view prefix;
    const char* suffix = nullptr;
};

}  // namespace

DexGcResult pruneDexClasses(
    const std::vector<DexClass>& classes,
    const std::vector<std::string>& rootBinaryNames,
    const std::map<std::string, std::string>& rootReasons) {
    detail::validateClassSet(classes);
    ByBinary byBinary = indexByBinary(classes);
    std::vector<char> kept(classes.size(), 0);
    std::vector<char> typeReached(classes.size(), 0);
    std::vector<std::string> reasons(classes.size());
    std::vector<size_t> work;
    auto keep = [&](size_t i, bool viaType, Why why) {
        if (viaType) typeReached[i] = 1;
        if (!kept[i]) {
            kept[i] = 1;
            reasons[i] = why.suffix
                ? std::string(why.prefix) + why.suffix
                : std::string(why.prefix);
            work.push_back(i);
        }
    };
    FlatStrMap<char> roots;
    roots.reserve(rootBinaryNames.size());
    for (const std::string& root : rootBinaryNames) {
        const size_t* at = byBinary.find(root);
        if (!at)
            detail::fail("dex-gc root class '" + root +
                         "' is not defined in the class set; "
                         "refusing to prune around a missing root");
        if (!roots.count(root)) {
            roots.insert(root);
            auto rit = rootReasons.find(root);
            keep(*at, true,
                 {rit == rootReasons.end()
                      ? std::string_view("root")
                      : std::string_view(rit->second),
                  nullptr});
        }
    }
    auto keepBinary = [&](std::string_view binary, bool viaType,
                          Why why) {
        if (const size_t* at = byBinary.find(binary))
            keep(*at, viaType, why);
    };
    while (!work.empty()) {
        size_t i = work.back();
        work.pop_back();
        const DexClass& cls = classes[i];
        // Inner class keeps its outer class (nest accessors and
        // EnclosingClass semantics assume the outer identity).
        size_t dollar = cls.binaryName.rfind('$');
        if (dollar != std::string::npos && dollar > 0)
            keepBinary(std::string_view(cls.binaryName).substr(0, dollar),
                       true, {cls.binaryName, " via outer-class"});
        detail::ClassRefs refs = detail::collectClassRefs(cls);
        for (const std::string& desc : refs.types) {
            size_t pos = 0;
            while (pos < desc.size() && desc[pos] == '[') ++pos;
            if (desc.size() >= pos + 3 && desc[pos] == 'L' &&
                desc.back() == ';')
                keepBinary(std::string_view(desc).substr(
                               pos + 1, desc.size() - pos - 2),
                           true, {cls.binaryName, " via type-ref"});
        }
        for (const std::string& str : refs.strings) {
            size_t named = findNameForm(byBinary, str);
            if (named != static_cast<size_t>(-1) && named != i)
                keep(named, false,
                     {cls.binaryName, " via reflection-string"});
            // Embedded descriptors (generic Signature strings and
            // any other text carrying L<binary>;): conservative
            // reflection edge, never a guess at a partial name.
            for (size_t at = str.find('L'); at != std::string::npos;
                 at = str.find('L', at + 1)) {
                size_t semi = str.find(';', at + 1);
                if (semi == std::string::npos) break;
                std::string_view cand =
                    std::string_view(str).substr(at + 1, semi - at - 1);
                if (cand.find('/') == std::string_view::npos) continue;
                bool shape = true;
                for (char c : cand) {
                    bool ok = (c >= 'a' && c <= 'z') ||
                              (c >= 'A' && c <= 'Z') ||
                              (c >= '0' && c <= '9') || c == '_' ||
                              c == '$' || c == '/';
                    if (!ok) { shape = false; break; }
                }
                if (shape)
                    keepBinary(cand, false,
                               {cls.binaryName,
                                " via reflection-string"});
            }
        }
    }
    DexGcResult result;
    result.report.totalClasses = classes.size();
    result.report.rootClasses = roots.size();
    for (size_t i = 0; i < classes.size(); ++i) {
        if (kept[i]) {
            result.report.keepReasons[classes[i].binaryName] =
                reasons[i];
            if (!typeReached[i]) ++result.report.reflectionKept;
            result.classes.push_back(classes[i]);
        } else {
            result.report.prunedNames.push_back(classes[i].binaryName);
        }
    }
    result.report.keptClasses = result.classes.size();
    return result;
}

DexMemberGcReport pruneDexMembers(
    std::vector<DexClass>& classes,
    const std::vector<std::string>& entryBinaryNames,
    const std::set<std::string>& nameRoots) {
    constexpr uint32_t kPublic = 0x0001, kPrivate = 0x0002,
                       kProtected = 0x0004, kStatic = 0x0008,
                       kFinal = 0x0010, kNative = 0x0100,
                       kAbstract = 0x0400, kAnnotation = 0x2000,
                       kEnum = 0x4000;
    DexMemberGcReport report;
    // Iterate to a fixpoint: a member referenced only by a pruned
    // member is itself unreferenced in the next round.
    for (int round = 0;; ++round) {
    const size_t methodsBefore = [&] {
        size_t n = 0;
        for (const DexClass& c : classes) n += c.methods.size();
        return n;
    }();
    const size_t fieldsBefore = [&] {
        size_t n = 0;
        for (const DexClass& c : classes) n += c.fields.size();
        return n;
    }();
    if (round == 0) {
        report.methodsTotal = methodsBefore;
        report.fieldsTotal = fieldsBefore;
    }
    report.methodsKept = 0;
    report.fieldsKept = 0;
    report.emptyMethodsKept = 0;
    report.emptyClassesKept = 0;
    ByBinary byBinary = indexByBinary(classes);
    FlatStrMap<char> entry;
    entry.reserve(entryBinaryNames.size());
    for (const std::string& name : entryBinaryNames)
        entry.insert(name);
    // Member names held as string constants in kept classes
    // (reflection / JNI-by-name from Java) plus the caller's
    // native-string roots. Recomputed each round so a name
    // string inside a pruned method stops rooting.
    std::set<std::string> nameKeep = nameRoots;
    for (const DexClass& cls : classes) {
        detail::ClassRefs refs = detail::collectClassRefs(cls);
        for (const std::string& str : refs.strings)
            nameKeep.insert(str);
    }
    // Referenced members from code fixups of kept classes. The
    // fixup set is the reference set: the emitter patches every
    // reference operand from a fixup, so a reference without one
    // would already ship a stale index.
    using MemberKey = std::tuple<std::string, std::string, std::string>;
    std::set<MemberKey> refMethods, refFields;
    auto ownerBinary = [](const std::string& desc) {
        if (desc.size() >= 3 && desc.front() == 'L' &&
            desc.back() == ';')
            return desc.substr(1, desc.size() - 2);
        return std::string();
    };
    for (const DexClass& cls : classes)
        for (const DexMethod& m : cls.methods)
            for (const DexRefFixup& f : m.fixups) {
                if (f.kind == DexRefFixup::Kind::Method)
                    refMethods.insert(
                        {ownerBinary(f.owner), f.name, f.descriptor});
                else if (f.kind == DexRefFixup::Kind::Field)
                    refFields.insert(
                        {ownerBinary(f.owner), f.name, f.descriptor});
            }
    // A reference to a member through a subclass names the
    // subclass as owner while the definition sits on a superclass
    // (invoke-virtual on an inherited method, iget of an
    // inherited field). Resolve each reference up the kept
    // hierarchy so the defining member is marked, not just the
    // named owner.
    auto markInherited = [&](std::set<MemberKey>& refs) {
        std::vector<MemberKey> extra;
        for (const MemberKey& key : refs) {
            std::string cur = std::get<0>(key);
            std::set<std::string> seen;
            while (!cur.empty() && seen.insert(cur).second) {
                const size_t* at = byBinary.find(cur);
                if (!at) break;
                const DexClass& cls = classes[*at];
                extra.push_back(
                    {cur, std::get<1>(key), std::get<2>(key)});
                // Interfaces can hold the definition too (default
                // methods, constants).
                for (const std::string& iface : cls.interfaces)
                    extra.push_back(
                        {iface, std::get<1>(key), std::get<2>(key)});
                cur = cls.superName;
            }
        }
        for (const MemberKey& key : extra) refs.insert(key);
    };
    markInherited(refMethods);
    markInherited(refFields);
    // Override relation inside the kept set: a method whose
    // name+descriptor is declared by both a class and a kept
    // subclass (or implemented interface) is a dispatch target
    // from either side.
    std::set<MemberKey> overrideMethods;
    for (const DexClass& cls : classes) {
        std::set<std::pair<std::string, std::string>> mine;
        for (const DexMethod& m : cls.methods)
            mine.insert({m.name, m.descriptor});
        std::string cur = cls.superName;
        std::set<std::string> seen;
        std::vector<std::string> supers;
        while (!cur.empty() && seen.insert(cur).second) {
            supers.push_back(cur);
            const size_t* at = byBinary.find(cur);
            if (!at) break;
            for (const std::string& iface :
                 classes[*at].interfaces)
                supers.push_back(iface);
            cur = classes[*at].superName;
        }
        for (const std::string& iface : cls.interfaces)
            supers.push_back(iface);
        for (const std::string& sup : supers) {
            const size_t* at = byBinary.find(sup);
            if (!at) continue;
            for (const DexMethod& m : classes[*at].methods)
                if (mine.count({m.name, m.descriptor})) {
                    overrideMethods.insert(
                        {sup, m.name, m.descriptor});
                    overrideMethods.insert(
                        {cls.binaryName, m.name, m.descriptor});
                }
        }
    }
    auto isEmptyBody = [](const DexMethod& m) {
        // return-void alone, or const/4 + return: no observable
        // effect beyond the dispatch itself.
        if (m.code.size() == 1 && m.code[0] == 0x000E) return true;
        if (m.code.size() == 2 && (m.code[0] & 0x00FF) == 0x12 &&
            (m.code[1] & 0x00FF) >= 0x0F &&
            (m.code[1] & 0x00FF) <= 0x11)
            return true;  // const/4 + return
        return false;
    };
    for (DexClass& cls : classes) {
        const bool isEntry = entry.count(cls.binaryName) != 0;
        bool externalSuper = false;
        if (!cls.superName.empty() &&
            cls.superName != "java/lang/Object" &&
            !byBinary.count(cls.superName))
            externalSuper = true;
        for (const std::string& iface : cls.interfaces)
            if (!byBinary.count(iface)) externalSuper = true;
        const bool isAnnotation =
            (cls.accessFlags & kAnnotation) != 0;
        bool serializable = false, parcelable = false;
        for (const std::string& iface : cls.interfaces) {
            if (iface == "java/io/Serializable") serializable = true;
            if (iface == "android/os/Parcelable") parcelable = true;
        }
        std::vector<DexMethod> keptMethods;
        for (const DexMethod& m : cls.methods) {
            const bool empty = isEmptyBody(m);
            bool keep = false;
            if (m.name == "<init>" || m.name == "<clinit>") keep = true;
            if (m.accessFlags & (kNative | kAbstract)) keep = true;
            if (refMethods.count(
                    {cls.binaryName, m.name, m.descriptor}))
                keep = true;
            if (overrideMethods.count(
                    {cls.binaryName, m.name, m.descriptor}))
                keep = true;
            if (isAnnotation) keep = true;
            if ((m.accessFlags & (kPublic | kProtected)) &&
                !(m.accessFlags & kPrivate) &&
                (isEntry || externalSuper))
                keep = true;
            if (serializable &&
                (m.name == "readObject" || m.name == "writeObject" ||
                 m.name == "readResolve" ||
                 m.name == "writeReplace" ||
                 m.name == "readObjectNoData"))
                keep = true;
            // Object-dispatch surface: the framework reaches
            // these through an Object reference on any subclass,
            // no static edge names the override.
            if (m.name == "finalize" || m.name == "clone" ||
                m.name == "toString" || m.name == "equals" ||
                m.name == "hashCode")
                keep = true;
            if ((cls.accessFlags & kEnum) &&
                (m.name == "values" || m.name == "valueOf"))
                keep = true;
            if (nameKeep.count(m.name)) keep = true;
            if (keep) {
                ++report.methodsKept;
                if (empty) ++report.emptyMethodsKept;
                keptMethods.push_back(m);
            } else {
                if (empty) ++report.emptyMethodsPruned;
                report.codeBytesPruned += 16 + m.code.size() * 2;
            }
        }
        cls.methods = std::move(keptMethods);
        std::vector<DexField> keptFields;
        for (const DexField& f : cls.fields) {
            bool keep = false;
            if (refFields.count({cls.binaryName, f.name, f.type}))
                keep = true;
            if ((f.accessFlags & (kPublic | kProtected)) &&
                (isEntry || externalSuper))
                keep = true;
            if ((f.accessFlags & (kStatic | kFinal)) ==
                    (kStatic | kFinal) &&
                f.constantValue)
                keep = true;
            if (f.name == "serialVersionUID" ||
                f.name == "serialPersistentFields")
                keep = true;
            if (parcelable && f.name == "CREATOR") keep = true;
            if ((cls.accessFlags & kEnum) &&
                (f.accessFlags & kEnum))
                keep = true;
            if (nameKeep.count(f.name)) keep = true;
            if (keep) {
                ++report.fieldsKept;
                keptFields.push_back(f);
            }
        }
        cls.fields = std::move(keptFields);
        // Empty class: nothing but constructors (and maybe the
        // lazy-registration hook). Kept as a type identity; the
        // count is reported, the class is not dropped here --
        // class-level reachability already decided it is named.
        bool emptyClass = cls.fields.empty();
        if (emptyClass)
            for (const DexMethod& m : cls.methods)
                if (m.name != "<init>" && m.name != "<clinit>" &&
                    m.name != "nativeRegister" &&
                    m.name != "nativeRelease" &&
                    m.name != "release" && m.name != "finalize")
                    emptyClass = false;
        if (emptyClass) ++report.emptyClassesKept;
    }
    if (report.methodsKept == methodsBefore &&
        report.fieldsKept == fieldsBefore)
        break;
    }
    return report;
}

DexJointResult pruneDexJoint(const std::vector<DexClass>& classes,
                             const DexJointOptions& options) {
    constexpr uint32_t kPublic = 0x0001, kPrivate = 0x0002,
                       kProtected = 0x0004, kStatic = 0x0008,
                       kFinal = 0x0010, kNative = 0x0100,
                       kAbstract = 0x0400, kAnnotation = 0x2000,
                       kEnum = 0x4000;
    detail::validateClassSet(classes);
    const size_t n = classes.size();
    ByBinary byBinary = indexByBinary(classes);
    auto isGenerated = [&](size_t i) {
        return options.generatedClasses.count(classes[i].binaryName) != 0;
    };
    FlatStrMap<char> entry;
    entry.reserve(options.entryClasses.size());
    for (const std::string& name : options.entryClasses)
        entry.insert(name);
    // Defined ancestors (superclass chain + interfaces, transitive)
    // and direct subclasses, for dispatch expansion.
    std::vector<std::vector<size_t>> ancestors(n), subclasses(n);
    std::vector<int> seenMark(n, 0);
    int seenGen = 0;
    for (size_t i = 0; i < n; ++i) {
        ++seenGen;
        std::vector<size_t> stack;
        auto push = [&](const std::string& binary) {
            const size_t* at = byBinary.find(binary);
            if (at && seenMark[*at] != seenGen) {
                seenMark[*at] = seenGen;
                stack.push_back(*at);
            }
        };
        push(classes[i].superName);
        for (const std::string& iface : classes[i].interfaces) push(iface);
        while (!stack.empty()) {
            size_t cur = stack.back();
            stack.pop_back();
            ancestors[i].push_back(cur);
            push(classes[cur].superName);
            for (const std::string& iface : classes[cur].interfaces)
                push(iface);
        }
        if (const size_t* sit = byBinary.find(classes[i].superName))
            subclasses[*sit].push_back(i);
        for (const std::string& iface : classes[i].interfaces) {
            if (const size_t* iit = byBinary.find(iface))
                subclasses[*iit].push_back(i);
        }
    }
    std::vector<char> externalSuper(n, 0), serializable(n, 0),
        parcelable(n, 0);
    for (size_t i = 0; i < n; ++i) {
        if (!classes[i].superName.empty() &&
            classes[i].superName != "java/lang/Object" &&
            !byBinary.count(classes[i].superName))
            externalSuper[i] = 1;
        for (const std::string& iface : classes[i].interfaces) {
            if (!byBinary.count(iface)) externalSuper[i] = 1;
            if (iface == "java/io/Serializable") serializable[i] = 1;
            if (iface == "android/os/Parcelable") parcelable[i] = 1;
        }
    }
    using MemberKey = std::tuple<std::string, std::string, std::string>;
    std::unordered_map<MemberViewKey, std::pair<size_t, size_t>,
                       MemberViewHash>
        methodAt, fieldAt;
    std::unordered_map<std::string_view,
                       std::vector<std::pair<size_t, size_t>>, ViewHash>
        methodsByName, fieldsByName;
    {
        size_t methodTotal = 0, fieldTotal = 0;
        for (size_t i = 0; i < n; ++i) {
            methodTotal += classes[i].methods.size();
            fieldTotal += classes[i].fields.size();
        }
        methodAt.reserve(methodTotal);
        fieldAt.reserve(fieldTotal);
        methodsByName.reserve(methodTotal / 2);
        fieldsByName.reserve(fieldTotal / 2);
    }
    for (size_t i = 0; i < n; ++i) {
        for (size_t mi = 0; mi < classes[i].methods.size(); ++mi) {
            const DexMethod& m = classes[i].methods[mi];
            methodAt[{classes[i].binaryName, m.name, m.descriptor}] = {i, mi};
            methodsByName[m.name].push_back({i, mi});
        }
        for (size_t fi = 0; fi < classes[i].fields.size(); ++fi) {
            const DexField& f = classes[i].fields[fi];
            fieldAt[{classes[i].binaryName, f.name, f.type}] = {i, fi};
            fieldsByName[f.name].push_back({i, fi});
        }
    }
    std::vector<char> keptClass(n, 0), typeReached(n, 0);
    std::vector<std::vector<char>> keptMethod(n), keptField(n);
    for (size_t i = 0; i < n; ++i) {
        keptMethod[i].assign(classes[i].methods.size(), 0);
        keptField[i].assign(classes[i].fields.size(), 0);
    }
    std::vector<std::string> reasons(n);
    // Native name roots (.so strings) apply to non-generated
    // classes only: a generated peer member is reached by name
    // only through explicit member roots (kept native glue) or a
    // reflection string in kept DEX code. The .so string pool
    // contains every ASCII identifier in log text and tables;
    // rooting peer members by it kept holder @code methods like
    // getLayout whose bodies dragged the component peer chain
    // back in (measured 2026-12-14).
    FlatStrMap<char> keptStrings;
    struct Work { int kind; size_t cls; size_t member; };  // 0 class 1 method 2 field
    std::vector<Work> work;
    std::function<void(size_t, bool, Why)> keepClass =
        [&](size_t i, bool viaType, Why why) {
            if (viaType) typeReached[i] = 1;
            if (!keptClass[i]) {
                keptClass[i] = 1;
                reasons[i] = why.suffix
                    ? std::string(why.prefix) + why.suffix
                    : std::string(why.prefix);
                work.push_back({0, i, 0});
            }
        };
    std::function<void(size_t, size_t)> keepMethod = [&](size_t i, size_t mi) {
        keepClass(i, true, {"root:member-root", nullptr});
        if (!keptMethod[i][mi]) {
            keptMethod[i][mi] = 1;
            work.push_back({1, i, mi});
        }
    };
    std::function<void(size_t, size_t)> keepField = [&](size_t i, size_t fi) {
        keepClass(i, true, {"root:member-root", nullptr});
        if (!keptField[i][fi]) {
            keptField[i][fi] = 1;
            work.push_back({2, i, fi});
        }
    };
    auto binaryOfDesc = [](const std::string& desc) {
        size_t pos = 0;
        while (pos < desc.size() && desc[pos] == '[') ++pos;
        if (desc.size() >= pos + 3 && desc[pos] == 'L' &&
            desc.back() == ';')
            return std::string_view(desc).substr(
                pos + 1, desc.size() - pos - 2);
        return std::string_view();
    };
    // Strong edge: keeps even a generated class.
    std::function<void(const std::string&, Why)> keepTypeStrong =
        [&](const std::string& desc, Why why) {
            if (const size_t* at = byBinary.find(binaryOfDesc(desc)))
                keepClass(*at, true, why);
        };
    // Descriptor mention: keeps non-generated classes only.
    std::function<void(const std::string&, Why)> keepTypeWeak =
        [&](const std::string& desc, Why why) {
            const size_t* at = byBinary.find(binaryOfDesc(desc));
            if (at && !isGenerated(*at)) keepClass(*at, true, why);
        };
    std::function<void(const DexValue&, Why)> keepValue =
        [&](const DexValue& v, Why why) {
            using Kind = DexValue::Kind;
            if (v.kind == Kind::Type) keepTypeStrong(v.text, why);
            if (v.kind == Kind::Field || v.kind == Kind::Method ||
                v.kind == Kind::Enum) {
                keepTypeStrong(v.owner, why);
                std::string_view binary = binaryOfDesc(v.owner);
                if (v.kind == Kind::Method) {
                    auto it = methodAt.find({binary, v.name, v.descriptor});
                    if (it != methodAt.end())
                        keepMethod(it->second.first, it->second.second);
                } else {
                    auto it = fieldAt.find({binary, v.name, v.descriptor});
                    if (it != fieldAt.end())
                        keepField(it->second.first, it->second.second);
                }
            }
            for (const DexValue& e : v.array) keepValue(e, why);
            if (v.annotation) {
                keepTypeStrong(v.annotation->type, why);
                for (const auto& el : v.annotation->elements)
                    keepValue(el.second, why);
            }
        };
    std::function<void(const std::vector<DexAnnotation>&, Why)>
        keepAnnotations = [&](const std::vector<DexAnnotation>& anns,
                              Why why) {
            for (const DexAnnotation& ann : anns) {
                keepTypeStrong(ann.type, why);
                for (const auto& el : ann.elements)
                    keepValue(el.second, why);
            }
        };
    auto keepReflectionString = [&](const std::string& s, size_t from) {
        size_t named = findNameForm(byBinary, s);
        if (named != static_cast<size_t>(-1) && named != from)
            keepClass(named, false,
                      {classes[from].binaryName,
                       " via reflection-string"});
        for (size_t at = s.find('L'); at != std::string::npos;
             at = s.find('L', at + 1)) {
            size_t semi = s.find(';', at + 1);
            if (semi == std::string::npos) break;
            std::string_view cand =
                std::string_view(s).substr(at + 1, semi - at - 1);
            if (cand.find('/') == std::string_view::npos) continue;
            bool shape = true;
            for (char c : cand) {
                bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                          (c >= '0' && c <= '9') || c == '_' || c == '$' ||
                          c == '/';
                if (!ok) { shape = false; break; }
            }
            if (shape) {
                const size_t* cit = byBinary.find(cand);
                if (cit && *cit != from)
                    keepClass(*cit, false,
                              {classes[from].binaryName,
                               " via reflection-string"});
            }
        }
    };
    // Member name reached as a string (reflection / JNI by name):
    // keep same-named members of already-kept classes. Class-local
    // rules below re-check keptStrings when a class is kept later.
    auto keepNamedMembers = [&](const std::string& name) {
        auto mit = methodsByName.find(name);
        if (mit != methodsByName.end())
            for (const auto& at : mit->second)
                if (keptClass[at.first]) keepMethod(at.first, at.second);
        auto fit = fieldsByName.find(name);
        if (fit != fieldsByName.end())
            for (const auto& at : fit->second)
                if (keptClass[at.first]) keepField(at.first, at.second);
    };
    // Roots, fail-closed on undefined names.
    FlatStrMap<char> rootSet;
    rootSet.reserve(options.roots.size());
    for (const std::string& root : options.roots) {
        const size_t* at = byBinary.find(root);
        if (!at)
            detail::fail("dex joint-gc root class '" + root +
                         "' is not defined in the class set; refusing "
                         "to prune around a missing root");
        if (!rootSet.count(root)) {
            rootSet.insert(root);
            auto rit = options.rootReasons.find(root);
            keepClass(*at, true,
                      {rit == options.rootReasons.end()
                           ? std::string_view("root")
                           : std::string_view(rit->second),
                       nullptr});
        }
    }
    for (const MemberKey& key : options.methodRoots) {
        auto it = methodAt.find({std::get<0>(key), std::get<1>(key),
                                 std::get<2>(key)});
        if (it == methodAt.end())
            detail::fail("dex joint-gc method root '" +
                         std::get<0>(key) + "." + std::get<1>(key) +
                         std::get<2>(key) +
                         "' is not defined; refusing to prune around "
                         "a missing native-reached method");
        keepMethod(it->second.first, it->second.second);
    }
    for (const MemberKey& key : options.fieldRoots) {
        auto it = fieldAt.find({std::get<0>(key), std::get<1>(key),
                                std::get<2>(key)});
        if (it == fieldAt.end())
            detail::fail("dex joint-gc field root '" + std::get<0>(key) +
                         "." + std::get<1>(key) + ":" +
                         std::get<2>(key) +
                         "' is not defined; refusing to prune around "
                         "a missing native-reached field");
        keepField(it->second.first, it->second.second);
    }
    auto asciiName = [](const std::string& name) {
        for (unsigned char c : name)
            if (c >= 0x80) return false;
        return true;
    };
    auto classLocalMethodKeep = [&](size_t i, const DexMethod& m) {
        const bool gen = isGenerated(i);
        const bool isEntry = entry.count(classes[i].binaryName) != 0;
        if (m.name == "<clinit>") return true;
        if (gen && (m.name == "nativeRegister" ||
                    m.name == "nativeRelease" || m.name == "release" ||
                    m.name == "finalize"))
            return true;
        if (m.name == "<init>") {
            if (!gen) return true;
            // Framework instantiation (manifest/layout/fragment)
            // reaches public/protected constructors of entry or
            // framework-subtype peers; a holder/Object peer is
            // created only through kept code or p7_create, both
            // explicit edges.
            return (isEntry || externalSuper[i]) &&
                   (m.accessFlags & (kPublic | kProtected)) &&
                   !(m.accessFlags & kPrivate);
        }
        if (!gen && (m.accessFlags & (kNative | kAbstract))) return true;
        if (classes[i].accessFlags & kAnnotation) return true;
        // Framework dispatch surface of a generated peer is its
        // ASCII-named overrides (onCreate/onDraw/onReceive...):
        // the framework cannot dispatch to a Chinese .t API name
        // it does not know, and every real caller of those --
        // kept DEX code, kept native glue, resource reflection
        // names -- is an explicit edge in this pass. Keeping all
        // public methods of a framework-subtype peer kept the
        // whole 窗口 API surface (41 methods) for a demo that
        // registers two peers. Non-generated classes keep the
        // conservative all-public rule.
        if ((m.accessFlags & (kPublic | kProtected)) &&
            !(m.accessFlags & kPrivate) && (isEntry || externalSuper[i]) &&
            (!gen || asciiName(m.name)))
            return true;
        if (serializable[i] &&
            (m.name == "readObject" || m.name == "writeObject" ||
             m.name == "readResolve" || m.name == "writeReplace" ||
             m.name == "readObjectNoData"))
            return true;
        if (m.name == "finalize" || m.name == "clone" ||
            m.name == "toString" || m.name == "equals" ||
            m.name == "hashCode")
            return true;
        if ((classes[i].accessFlags & kEnum) &&
            (m.name == "values" || m.name == "valueOf"))
            return true;
        if (keptStrings.count(m.name)) return true;
        if (options.reflectionNames.count(m.name)) return true;
        if (!gen && options.nameRoots.count(m.name)) return true;
        return false;
    };
    auto classLocalFieldKeep = [&](size_t i, const DexField& f) {
        const bool isEntry = entry.count(classes[i].binaryName) != 0;
        if (isGenerated(i) && f.name == "mNativeHandle") return true;
        if ((f.accessFlags & (kPublic | kProtected)) &&
            (isEntry || externalSuper[i]))
            return true;
        if ((f.accessFlags & (kStatic | kFinal)) == (kStatic | kFinal) &&
            f.constantValue)
            return true;
        if (f.name == "serialVersionUID" ||
            f.name == "serialPersistentFields")
            return true;
        if (parcelable[i] && f.name == "CREATOR") return true;
        if ((classes[i].accessFlags & kEnum) && (f.accessFlags & kEnum))
            return true;
        if (keptStrings.count(f.name)) return true;
        if (options.reflectionNames.count(f.name)) return true;
        if (!isGenerated(i) && options.nameRoots.count(f.name))
            return true;
        return false;
    };
    while (!work.empty()) {
        Work w = work.back();
        work.pop_back();
        const DexClass& cls = classes[w.cls];
        const Why why{cls.binaryName, " via type-ref"};
        if (w.kind == 0) {
            size_t dollar = cls.binaryName.rfind('$');
            if (dollar != std::string::npos && dollar > 0) {
                const size_t* at = byBinary.find(
                    std::string_view(cls.binaryName).substr(0, dollar));
                if (at)
                    keepClass(*at, true,
                              {cls.binaryName, " via outer-class"});
            }
            if (!cls.superName.empty()) {
                if (const size_t* at = byBinary.find(cls.superName))
                    keepClass(*at, true, why);
            }
            for (const std::string& iface : cls.interfaces) {
                if (const size_t* at = byBinary.find(iface))
                    keepClass(*at, true, why);
            }
            keepAnnotations(cls.annotations, why);
            for (size_t mi = 0; mi < cls.methods.size(); ++mi)
                if (classLocalMethodKeep(w.cls, cls.methods[mi]))
                    keepMethod(w.cls, mi);
            for (size_t fi = 0; fi < cls.fields.size(); ++fi)
                if (classLocalFieldKeep(w.cls, cls.fields[fi]))
                    keepField(w.cls, fi);
            // Dispatch: an override of a kept ancestor method in a
            // newly kept class is a dispatch target.
            for (size_t anc : ancestors[w.cls])
                for (size_t mi = 0; mi < classes[anc].methods.size(); ++mi) {
                    if (!keptMethod[anc][mi]) continue;
                    const DexMethod& am = classes[anc].methods[mi];
                    auto it = methodAt.find(
                        {cls.binaryName, am.name, am.descriptor});
                    if (it != methodAt.end())
                        keepMethod(it->second.first, it->second.second);
                }
        } else if (w.kind == 1) {
            const DexMethod& m = cls.methods[w.member];
            detail::MethodDescriptor md =
                detail::parseMethodDescriptor(m.descriptor, "joint-gc");
            keepTypeWeak(md.returnType, why);
            for (const std::string& p : md.params) keepTypeWeak(p, why);
            keepAnnotations(m.annotations, why);
            for (const auto& pa : m.parameterAnnotations)
                keepAnnotations(pa, why);
            if (m.annotationDefault) keepValue(*m.annotationDefault, why);
            for (const DexTry& t : m.tries)
                for (const auto& h : t.handlers) keepTypeStrong(h.first, why);
            for (const DexRefFixup& f : m.fixups) {
                switch (f.kind) {
                    case DexRefFixup::Kind::String:
                        if (!keptStrings.count(f.name)) {
                            keptStrings.insert(f.name);
                            keepNamedMembers(f.name);
                        }
                        keepReflectionString(f.name, w.cls);
                        break;
                    case DexRefFixup::Kind::Type:
                        keepTypeStrong(f.descriptor, why);
                        break;
                    case DexRefFixup::Kind::Field: {
                        keepTypeStrong(f.owner, why);
                        std::string_view binary = binaryOfDesc(f.owner);
                        auto it = fieldAt.find({binary, f.name, f.descriptor});
                        if (it != fieldAt.end())
                            keepField(it->second.first, it->second.second);
                        const size_t* oit = byBinary.find(binary);
                        if (oit)
                            for (size_t anc : ancestors[*oit]) {
                                auto ait = fieldAt.find(
                                    {classes[anc].binaryName, f.name,
                                     f.descriptor});
                                if (ait != fieldAt.end())
                                    keepField(ait->second.first,
                                              ait->second.second);
                            }
                        break;
                    }
                    case DexRefFixup::Kind::Method: {
                        keepTypeStrong(f.owner, why);
                        std::string_view binary = binaryOfDesc(f.owner);
                        auto it =
                            methodAt.find({binary, f.name, f.descriptor});
                        if (it != methodAt.end())
                            keepMethod(it->second.first, it->second.second);
                        const size_t* oit = byBinary.find(binary);
                        if (oit) {
                            for (size_t anc : ancestors[*oit]) {
                                auto ait = methodAt.find(
                                    {classes[anc].binaryName, f.name,
                                     f.descriptor});
                                if (ait != methodAt.end())
                                    keepMethod(ait->second.first,
                                               ait->second.second);
                            }
                            // Overrides in already-kept subclasses
                            // are dispatch targets of this call.
                            std::vector<size_t> stack =
                                subclasses[*oit];
                            ++seenGen;
                            while (!stack.empty()) {
                                size_t sub = stack.back();
                                stack.pop_back();
                                if (seenMark[sub] == seenGen) continue;
                                seenMark[sub] = seenGen;
                                for (size_t s2 : subclasses[sub])
                                    stack.push_back(s2);
                                if (!keptClass[sub]) continue;
                                auto sit = methodAt.find(
                                    {classes[sub].binaryName, f.name,
                                     f.descriptor});
                                if (sit != methodAt.end())
                                    keepMethod(sit->second.first,
                                               sit->second.second);
                            }
                        }
                        break;
                    }
                }
            }
            // Override expansion: ancestors' same-signature method
            // and kept subclasses' override dispatch together.
            for (size_t anc : ancestors[w.cls]) {
                auto it = methodAt.find(
                    {classes[anc].binaryName, m.name, m.descriptor});
                if (it != methodAt.end())
                    keepMethod(it->second.first, it->second.second);
            }
            std::vector<size_t> stack = subclasses[w.cls];
            ++seenGen;
            while (!stack.empty()) {
                size_t sub = stack.back();
                stack.pop_back();
                if (seenMark[sub] == seenGen) continue;
                seenMark[sub] = seenGen;
                for (size_t s2 : subclasses[sub]) stack.push_back(s2);
                if (!keptClass[sub]) continue;
                auto it = methodAt.find(
                    {classes[sub].binaryName, m.name, m.descriptor});
                if (it != methodAt.end())
                    keepMethod(it->second.first, it->second.second);
            }
        } else {
            const DexField& f = cls.fields[w.member];
            // A public/protected field's type may be set by the
            // framework/reflection; a private field's value only
            // flows through kept code, which is a strong edge of
            // its own.
            if ((f.accessFlags & (kPublic | kProtected)) &&
                (!isGenerated(w.cls) ||
                 entry.count(cls.binaryName) || asciiName(f.name)))
                keepTypeStrong(f.type, why);
            else
                keepTypeWeak(f.type, why);
            if (f.constantValue) keepValue(*f.constantValue, why);
            keepAnnotations(f.annotations, why);
        }
    }
    DexJointResult result;
    result.report.totalClasses = n;
    result.report.rootClasses = rootSet.size();
    auto isEmptyBody = [](const DexMethod& m) {
        if (m.code.size() == 1 && m.code[0] == 0x000E) return true;
        if (m.code.size() == 2 && (m.code[0] & 0x00FF) == 0x12 &&
            (m.code[1] & 0x00FF) >= 0x0F && (m.code[1] & 0x00FF) <= 0x11)
            return true;
        return false;
    };
    for (size_t i = 0; i < n; ++i) {
        if (!keptClass[i]) {
            result.report.prunedNames.push_back(classes[i].binaryName);
            continue;
        }
        result.report.keepReasons[classes[i].binaryName] = reasons[i];
        if (!typeReached[i]) ++result.report.reflectionKept;
        DexClass out = classes[i];
        result.member.methodsTotal += classes[i].methods.size();
        result.member.fieldsTotal += classes[i].fields.size();
        std::vector<DexMethod> methods;
        for (size_t mi = 0; mi < classes[i].methods.size(); ++mi) {
            const DexMethod& m = classes[i].methods[mi];
            if (keptMethod[i][mi]) {
                ++result.member.methodsKept;
                if (isEmptyBody(m)) ++result.member.emptyMethodsKept;
                result.keptMethods.insert(
                    {classes[i].binaryName, m.name, m.descriptor});
                methods.push_back(m);
            } else {
                if (isEmptyBody(m)) ++result.member.emptyMethodsPruned;
                result.member.codeBytesPruned += 16 + m.code.size() * 2;
            }
        }
        out.methods = std::move(methods);
        std::vector<DexField> fields;
        for (size_t fi = 0; fi < classes[i].fields.size(); ++fi) {
            const DexField& f = classes[i].fields[fi];
            if (keptField[i][fi]) {
                ++result.member.fieldsKept;
                result.keptFields.insert(
                    {classes[i].binaryName, f.name, f.type});
                fields.push_back(f);
            }
        }
        out.fields = std::move(fields);
        bool emptyClass = out.fields.empty();
        if (emptyClass)
            for (const DexMethod& m : out.methods)
                if (m.name != "<init>" && m.name != "<clinit>" &&
                    m.name != "nativeRegister" &&
                    m.name != "nativeRelease" && m.name != "release" &&
                    m.name != "finalize")
                    emptyClass = false;
        if (emptyClass) ++result.member.emptyClassesKept;
        result.classes.push_back(std::move(out));
    }
    result.report.keptClasses = result.classes.size();
    return result;
}

std::vector<DexFile> emitDexFiles(
    const std::vector<DexClass>& classes,
    const std::vector<std::string>& mainClassNames, uint32_t maxRefs,
    uint32_t dexVersion) {
    std::vector<DexFile> files;
    for (const std::vector<DexClass>& group :
         partitionDexClasses(classes, mainClassNames, maxRefs))
        files.push_back(emitDexFile(group, dexVersion));
    return files;
}

}  // namespace aster::dex
