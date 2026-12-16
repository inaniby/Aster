// P4 backend-dex: DEX 038 emitter. Header/map/string/type/proto/
// field/method/class_defs tables plus the data section (string data,
// type lists, annotations, static values, debug info, code items,
// class data), with Adler32 checksum and SHA-1 signature. Tables come
// from the shared reference collection in multidex.cpp, so emission
// and countDexRefs agree by construction. Written from the DEX format
// specification; tiecc's backend-dex is a behavioural reference only
// (S4-AT-19 (a): no code copied).
#include "backend-dex/dex_emit.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <set>
#include <utility>

#include "backend-dex/dex_internal.h"

namespace aster::dex {
namespace {

using detail::RefTables;

constexpr uint32_t kAccStatic = 0x0008;
constexpr uint32_t kAccPrivate = 0x0002;
constexpr uint32_t kAccNative = 0x0100;
constexpr uint32_t kAccAbstract = 0x0400;
constexpr uint32_t kNoIndex = 0xFFFFFFFFu;
constexpr uint32_t kMaxTableRefs = 65535;

// ---- byte writer ----------------------------------------------------
struct Writer {
    std::vector<uint8_t> bytes;
    uint32_t pos() const { return static_cast<uint32_t>(bytes.size()); }
    void u8(uint32_t v) { bytes.push_back(static_cast<uint8_t>(v)); }
    void u16(uint32_t v) {
        u8(v);
        u8(v >> 8);
    }
    void u32(uint32_t v) {
        u8(v);
        u8(v >> 8);
        u8(v >> 16);
        u8(v >> 24);
    }
    void raw(const void* data, size_t size) {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        bytes.insert(bytes.end(), p, p + size);
    }
    void raw(const std::string& s) { raw(s.data(), s.size()); }
    void uleb(uint32_t v) {
        do {
            uint8_t b = static_cast<uint8_t>(v & 0x7F);
            v >>= 7;
            if (v) b |= 0x80;
            u8(b);
        } while (v);
    }
    void sleb(int32_t v) {
        bool more = true;
        while (more) {
            uint8_t b = static_cast<uint8_t>(v & 0x7F);
            v >>= 7;  // arithmetic shift
            if ((v == 0 && !(b & 0x40)) || (v == -1 && (b & 0x40)))
                more = false;
            else
                b |= 0x80;
            u8(b);
        }
    }
    void align4() {
        while (bytes.size() % 4) u8(0);
    }
    void patchU32(uint32_t offset, uint32_t v) {
        bytes[offset] = static_cast<uint8_t>(v);
        bytes[offset + 1] = static_cast<uint8_t>(v >> 8);
        bytes[offset + 2] = static_cast<uint8_t>(v >> 16);
        bytes[offset + 3] = static_cast<uint8_t>(v >> 24);
    }
    uint32_t reserveU32() {
        uint32_t at = pos();
        u32(0);
        return at;
    }
};

// ---- hashes ---------------------------------------------------------
uint32_t adler32(const uint8_t* data, size_t size) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < size; ++i) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

std::array<uint8_t, 20> sha1(const uint8_t* data, size_t size) {
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u,
                     0xC3D2E1F0u};
    auto rol = [](uint32_t v, int n) { return (v << n) | (v >> (32 - n)); };
    std::vector<uint8_t> msg(data, data + size);
    uint64_t bitLen = static_cast<uint64_t>(size) * 8;
    msg.push_back(0x80);
    while (msg.size() % 64 != 56) msg.push_back(0);
    for (int i = 7; i >= 0; --i)
        msg.push_back(static_cast<uint8_t>(bitLen >> (i * 8)));
    for (size_t chunk = 0; chunk < msg.size(); chunk += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t(msg[chunk + i * 4]) << 24) |
                   (uint32_t(msg[chunk + i * 4 + 1]) << 16) |
                   (uint32_t(msg[chunk + i * 4 + 2]) << 8) |
                   uint32_t(msg[chunk + i * 4 + 3]);
        for (int i = 16; i < 80; ++i)
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
            uint32_t tmp = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = tmp;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    std::array<uint8_t, 20> out{};
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 4; ++j)
            out[i * 4 + j] = static_cast<uint8_t>(h[i] >> (24 - j * 8));
    return out;
}

// ---- encoded values / annotations -----------------------------------
void writeEncodedAnnotation(Writer& w, const DexAnnotation& ann,
                            const RefTables& tables);

int signedByteCount(int64_t v) {
    for (int n = 1; n < 8; ++n) {
        int64_t lo = -(int64_t(1) << (n * 8 - 1));
        int64_t hi = (int64_t(1) << (n * 8 - 1)) - 1;
        if (v >= lo && v <= hi) return n;
    }
    return 8;
}
int unsignedByteCount(uint64_t v) {
    int n = 1;
    while (v > 0xFF) {
        v >>= 8;
        ++n;
    }
    return n;
}

void writeEncodedValue(Writer& w, const DexValue& v,
                       const RefTables& tables) {
    using Kind = DexValue::Kind;
    auto writeSized = [&w](uint32_t type, uint64_t payload, int byteCount) {
        w.u8((static_cast<uint32_t>(byteCount - 1) << 5) | type);
        for (int i = 0; i < byteCount; ++i)
            w.u8(static_cast<uint32_t>(payload >> (i * 8)));
    };
    switch (v.kind) {
        case Kind::Null:
            w.u8(0x1E);
            break;
        case Kind::Bool:
            w.u8((static_cast<uint32_t>(v.integer ? 1 : 0) << 5) | 0x1F);
            break;
        case Kind::Byte:
            writeSized(0x00, static_cast<uint64_t>(v.integer),
                       signedByteCount(v.integer));
            break;
        case Kind::Short:
            writeSized(0x02, static_cast<uint64_t>(v.integer),
                       signedByteCount(v.integer));
            break;
        case Kind::Char:
            writeSized(0x03, static_cast<uint64_t>(v.integer),
                       unsignedByteCount(static_cast<uint64_t>(v.integer)));
            break;
        case Kind::Int:
            writeSized(0x04, static_cast<uint64_t>(v.integer),
                       signedByteCount(v.integer));
            break;
        case Kind::Long:
            writeSized(0x06, static_cast<uint64_t>(v.integer),
                       signedByteCount(v.integer));
            break;
        case Kind::Float: {
            // Right-extended: drop trailing zero bytes of the bits.
            uint32_t bits = static_cast<uint32_t>(v.bits);
            int n = 4;
            while (n > 1 && (bits & 0xFF) == 0) {
                bits >>= 8;
                --n;
            }
            writeSized(0x10, bits, n);
            break;
        }
        case Kind::Double: {
            uint64_t bits = v.bits;
            int n = 8;
            while (n > 1 && (bits & 0xFF) == 0) {
                bits >>= 8;
                --n;
            }
            writeSized(0x11, bits, n);
            break;
        }
        case Kind::String: {
            uint32_t idx = tables.stringIdx(v.text);
            writeSized(0x17, idx, unsignedByteCount(idx));
            break;
        }
        case Kind::Type: {
            uint32_t idx = tables.typeIdx(v.text);
            writeSized(0x18, idx, unsignedByteCount(idx));
            break;
        }
        case Kind::Field:
        case Kind::Enum: {
            uint32_t idx = tables.fieldIdx(
                detail::FieldKey{v.owner, v.name, v.descriptor});
            writeSized(v.kind == Kind::Field ? 0x19 : 0x1B, idx,
                       unsignedByteCount(idx));
            break;
        }
        case Kind::Method: {
            uint32_t idx = tables.methodIdx(
                detail::MethodKey{v.owner, v.name, v.descriptor});
            writeSized(0x1A, idx, unsignedByteCount(idx));
            break;
        }
        case Kind::Array:
            w.u8(0x1C);
            w.uleb(static_cast<uint32_t>(v.array.size()));
            for (const DexValue& e : v.array) writeEncodedValue(w, e, tables);
            break;
        case Kind::Annotation:
            w.u8(0x1D);
            writeEncodedAnnotation(w, *v.annotation, tables);
            break;
    }
}

void writeEncodedAnnotation(Writer& w, const DexAnnotation& ann,
                            const RefTables& tables) {
    w.uleb(tables.typeIdx(ann.type));
    std::vector<const std::pair<std::string, DexValue>*> elements;
    for (const auto& e : ann.elements) elements.push_back(&e);
    std::sort(elements.begin(), elements.end(),
              [&tables](const auto* a, const auto* b) {
                  return tables.stringIdx(a->first) <
                         tables.stringIdx(b->first);
              });
    w.uleb(static_cast<uint32_t>(elements.size()));
    for (const auto* e : elements) {
        w.uleb(tables.stringIdx(e->first));
        writeEncodedValue(w, e->second, tables);
    }
}

// Class annotations as emitted: model annotations plus the synthesized
// AnnotationDefault system annotation carrying method defaults.
std::vector<DexAnnotation> effectiveClassAnnotations(const DexClass& cls) {
    std::vector<DexAnnotation> anns = cls.annotations;
    DexAnnotation defaults;
    defaults.type = "Ldalvik/annotation/AnnotationDefault;";
    defaults.visibility = 2;  // system
    for (const DexMethod& method : cls.methods)
        if (method.annotationDefault)
            defaults.elements.emplace_back(method.name,
                                           *method.annotationDefault);
    if (!defaults.elements.empty()) anns.push_back(std::move(defaults));
    return anns;
}

DexValue defaultStaticValue(const std::string& type) {
    using Kind = DexValue::Kind;
    if (type == "Z") return DexValue::boolean(false);
    if (type == "B") return DexValue::integerValue(Kind::Byte, 0);
    if (type == "S") return DexValue::integerValue(Kind::Short, 0);
    if (type == "C") return DexValue::integerValue(Kind::Char, 0);
    if (type == "I") return DexValue::integerValue(Kind::Int, 0);
    if (type == "J") return DexValue::integerValue(Kind::Long, 0);
    if (type == "F" || type == "D") {
        DexValue v;
        v.kind = type == "F" ? Kind::Float : Kind::Double;
        v.bits = 0;
        return v;
    }
    return DexValue::null();
}

bool isDirectMethod(const DexMethod& method) {
    return (method.accessFlags & (kAccStatic | kAccPrivate)) != 0 ||
           method.name == "<init>" || method.name == "<clinit>";
}

// Map-list bookkeeping: first offset and item count per section type.
struct MapSections {
    std::map<uint16_t, std::pair<uint32_t, uint32_t>> entries;  // type -> {count, firstOff}
    void note(uint16_t type, uint32_t offset, uint32_t count = 1) {
        auto& slot = entries[type];
        if (slot.first == 0) slot.second = offset;
        slot.first += count;
    }
};

}  // namespace

DexFile emitDexFile(const std::vector<DexClass>& classes,
                    uint32_t dexVersion) {
    if (dexVersion != 38)
        detail::fail("unsupported dex version " +
                     std::to_string(dexVersion) + " (only 038)");
    std::vector<size_t> classOrder;
    RefTables tables = detail::buildRefTables(classes, &classOrder);
    auto checkTable = [](const char* name, size_t size) {
        if (size > kMaxTableRefs)
            detail::fail(std::string(name) + " table has " +
                         std::to_string(size) +
                         " entries, over the 65535 limit");
    };
    checkTable("type", tables.types.size());
    checkTable("proto", tables.protos.size());
    checkTable("field", tables.fields.size());
    checkTable("method", tables.methods.size());

    Writer w;
    MapSections map;
    w.bytes.resize(0x70, 0);  // header, patched at the end
    map.note(0x0000, 0);

    // ---- id tables --------------------------------------------------
    uint32_t stringIdsOff = tables.strings.empty() ? 0 : w.pos();
    std::vector<uint32_t> stringIdPatches;
    for (size_t i = 0; i < tables.strings.size(); ++i)
        stringIdPatches.push_back(w.reserveU32());
    if (!tables.strings.empty())
        map.note(0x0001, stringIdsOff,
                 static_cast<uint32_t>(tables.strings.size()));

    uint32_t typeIdsOff = tables.types.empty() ? 0 : w.pos();
    for (const std::string& type : tables.types)
        w.u32(tables.stringIdx(type));
    if (!tables.types.empty())
        map.note(0x0002, typeIdsOff,
                 static_cast<uint32_t>(tables.types.size()));

    uint32_t protoIdsOff = tables.protos.empty() ? 0 : w.pos();
    std::vector<uint32_t> protoParamPatches;
    for (const detail::ProtoKey& proto : tables.protos) {
        detail::MethodDescriptor md{proto.returnType, proto.params};
        w.u32(tables.stringIdx(detail::shortyOf(md)));
        w.u16(tables.typeIdx(proto.returnType));
        w.u16(0);
        protoParamPatches.push_back(w.reserveU32());
    }
    if (!tables.protos.empty())
        map.note(0x0003, protoIdsOff,
                 static_cast<uint32_t>(tables.protos.size()));

    uint32_t fieldIdsOff = tables.fields.empty() ? 0 : w.pos();
    for (const detail::FieldKey& field : tables.fields) {
        w.u16(tables.typeIdx(field.owner));
        w.u16(tables.typeIdx(field.descriptor));
        w.u32(tables.stringIdx(field.name));
    }
    if (!tables.fields.empty())
        map.note(0x0004, fieldIdsOff,
                 static_cast<uint32_t>(tables.fields.size()));

    uint32_t methodIdsOff = tables.methods.empty() ? 0 : w.pos();
    for (const detail::MethodKey& method : tables.methods) {
        detail::MethodDescriptor md =
            detail::parseMethodDescriptor(method.descriptor, "method");
        w.u16(tables.typeIdx(method.owner));
        w.u16(tables.protoIdx(detail::ProtoKey{md.returnType, md.params}));
        w.u32(tables.stringIdx(method.name));
    }
    if (!tables.methods.empty())
        map.note(0x0005, methodIdsOff,
                 static_cast<uint32_t>(tables.methods.size()));

    uint32_t classDefsOff = classes.empty() ? 0 : w.pos();
    std::vector<uint32_t> classDefPatches;  // per class in classOrder
    for (size_t i = 0; i < classes.size(); ++i) {
        classDefPatches.push_back(w.pos());
        for (int k = 0; k < 8; ++k) w.u32(0);
    }
    if (!classes.empty())
        map.note(0x0006, classDefsOff,
                 static_cast<uint32_t>(classes.size()));

    const uint32_t dataOff = w.pos();

    // ---- string data ------------------------------------------------
    for (size_t i = 0; i < tables.strings.size(); ++i) {
        const std::string& s = tables.strings[i];
        w.patchU32(stringIdPatches[i], w.pos());
        if (i == 0) map.note(0x2002, w.pos(),
                             static_cast<uint32_t>(tables.strings.size()));
        w.uleb(static_cast<uint32_t>(
            detail::utf16Units(s, "string table").size()));
        w.raw(detail::encodeMutf8(s, "string table"));
        w.u8(0);
    }

    // ---- type lists (proto params + class interfaces), deduped ------
    std::map<std::vector<uint16_t>, uint32_t> typeListOffsets;
    {
        std::set<std::vector<uint16_t>> wanted;
        for (const detail::ProtoKey& proto : tables.protos) {
            if (proto.params.empty()) continue;
            std::vector<uint16_t> list;
            for (const std::string& p : proto.params)
                list.push_back(static_cast<uint16_t>(tables.typeIdx(p)));
            wanted.insert(list);
        }
        for (const DexClass& cls : classes) {
            if (cls.interfaces.empty()) continue;
            std::vector<uint16_t> list;
            for (const std::string& iface : cls.interfaces)
                list.push_back(static_cast<uint16_t>(tables.typeIdx(
                    detail::classDescriptorOf(iface))));
            std::sort(list.begin(), list.end());
            wanted.insert(list);
        }
        for (const std::vector<uint16_t>& list : wanted) {
            w.align4();
            if (typeListOffsets.empty()) map.note(0x1001, w.pos(), 0);
            map.entries[0x1001].first += 1;
            typeListOffsets[list] = w.pos();
            w.u32(static_cast<uint32_t>(list.size()));
            for (uint16_t idx : list) w.u16(idx);
            if (list.size() % 2) w.u16(0);
        }
    }
    for (size_t i = 0; i < tables.protos.size(); ++i) {
        const detail::ProtoKey& proto = tables.protos[i];
        if (proto.params.empty()) continue;
        std::vector<uint16_t> list;
        for (const std::string& p : proto.params)
            list.push_back(static_cast<uint16_t>(tables.typeIdx(p)));
        w.patchU32(protoParamPatches[i], typeListOffsets[list]);
    }

    // ---- annotation items, deduped by encoded bytes -----------------
    std::map<std::string, uint32_t> annotationItemOffsets;
    auto annotationItemBytes = [&tables](const DexAnnotation& ann) {
        Writer item;
        item.u8(ann.visibility);
        writeEncodedAnnotation(item, ann, tables);
        return std::string(item.bytes.begin(), item.bytes.end());
    };
    {
        std::set<std::string> wanted;
        auto collect = [&](const std::vector<DexAnnotation>& anns) {
            for (const DexAnnotation& ann : anns)
                wanted.insert(annotationItemBytes(ann));
        };
        for (const DexClass& cls : classes) {
            collect(effectiveClassAnnotations(cls));
            for (const DexField& f : cls.fields) collect(f.annotations);
            for (const DexMethod& m : cls.methods) {
                collect(m.annotations);
                for (const auto& p : m.parameterAnnotations) collect(p);
            }
        }
        for (const std::string& item : wanted) {
            if (annotationItemOffsets.empty()) map.note(0x2004, w.pos(), 0);
            map.entries[0x2004].first += 1;
            annotationItemOffsets[item] = w.pos();
            w.raw(item);
        }
    }
    // Annotation set for one element; 0 when it has no annotations.
    // Sets are deduped by content and emitted on first use in a
    // deterministic walk (classes in class_defs order).
    std::map<std::vector<uint32_t>, uint32_t> annotationSetOffsets;
    auto annotationSetOff = [&](const std::vector<DexAnnotation>& anns) -> uint32_t {
        if (anns.empty()) return 0;
        std::vector<const DexAnnotation*> sorted;
        for (const DexAnnotation& ann : anns) sorted.push_back(&ann);
        std::sort(sorted.begin(), sorted.end(),
                  [&tables](const DexAnnotation* a, const DexAnnotation* b) {
                      return tables.typeIdx(a->type) < tables.typeIdx(b->type);
                  });
        std::vector<uint32_t> entries;
        for (const DexAnnotation* ann : sorted)
            entries.push_back(annotationItemOffsets[annotationItemBytes(*ann)]);
        auto it = annotationSetOffsets.find(entries);
        if (it != annotationSetOffsets.end()) return it->second;
        w.align4();
        if (annotationSetOffsets.empty()) map.note(0x1003, w.pos(), 0);
        map.entries[0x1003].first += 1;
        uint32_t off = w.pos();
        annotationSetOffsets[entries] = off;
        w.u32(static_cast<uint32_t>(entries.size()));
        for (uint32_t entry : entries) w.u32(entry);
        return off;
    };
    std::map<std::vector<uint32_t>, uint32_t> refListOffsets;
    auto annotationRefListOff =
        [&](const std::vector<std::vector<DexAnnotation>>& params) -> uint32_t {
        std::vector<uint32_t> entries;
        bool any = false;
        for (const auto& paramAnns : params) {
            uint32_t off = annotationSetOff(paramAnns);
            entries.push_back(off);
            if (off) any = true;
        }
        if (!any) return 0;
        auto it = refListOffsets.find(entries);
        if (it != refListOffsets.end()) return it->second;
        w.align4();
        if (refListOffsets.empty()) map.note(0x1002, w.pos(), 0);
        map.entries[0x1002].first += 1;
        uint32_t off = w.pos();
        refListOffsets[entries] = off;
        w.u32(static_cast<uint32_t>(entries.size()));
        for (uint32_t entry : entries) w.u32(entry);
        return off;
    };

    // Per-class emitted pieces, computed in class_defs order.
    struct ClassPieces {
        uint32_t annotationsOff = 0;
        uint32_t staticValuesOff = 0;
        uint32_t classDataOff = 0;
        std::map<const DexMethod*, uint32_t> codeOffsets;
        std::map<const DexMethod*, uint32_t> debugOffsets;
    };
    std::vector<ClassPieces> pieces(classes.size());

    // Map-list sections must be contiguous by type (dexdump
    // verifies a section by walking its count items from its
    // offset; P7g D8 evidence: annotation sets interleaved
    // with directories made dexdump reject the dex). Emit all
    // annotation sets first, then all ref lists, then the
    // directories below; the dedup maps make the directory
    // pass reuse these offsets without emitting again.
    for (size_t order = 0; order < classOrder.size(); ++order) {
        const DexClass& cls = classes[classOrder[order]];
        annotationSetOff(effectiveClassAnnotations(cls));
        for (const DexField& field : cls.fields)
            annotationSetOff(field.annotations);
        for (const DexMethod& method : cls.methods) {
            annotationSetOff(method.annotations);
            for (const auto& paramAnns :
                 method.parameterAnnotations)
                annotationSetOff(paramAnns);
        }
    }
    for (size_t order = 0; order < classOrder.size(); ++order) {
        const DexClass& cls = classes[classOrder[order]];
        for (const DexMethod& method : cls.methods)
            if (!method.parameterAnnotations.empty())
                annotationRefListOff(method.parameterAnnotations);
    }

    // Annotation directories.
    for (size_t order = 0; order < classOrder.size(); ++order) {
        const DexClass& cls = classes[classOrder[order]];
        const std::string selfDesc = detail::classDescriptorOf(cls.binaryName);
        uint32_t classSetOff =
            annotationSetOff(effectiveClassAnnotations(cls));
        std::vector<std::pair<uint32_t, uint32_t>> fieldEntries;
        for (const DexField& field : cls.fields) {
            uint32_t off = annotationSetOff(field.annotations);
            if (off)
                fieldEntries.emplace_back(
                    tables.fieldIdx(detail::FieldKey{selfDesc, field.name,
                                                     field.type}),
                    off);
        }
        std::vector<std::pair<uint32_t, uint32_t>> methodEntries;
        std::vector<std::pair<uint32_t, uint32_t>> paramEntries;
        for (const DexMethod& method : cls.methods) {
            uint32_t methodIdx = tables.methodIdx(detail::MethodKey{
                selfDesc, method.name, method.descriptor});
            uint32_t off = annotationSetOff(method.annotations);
            if (off) methodEntries.emplace_back(methodIdx, off);
            if (!method.parameterAnnotations.empty()) {
                uint32_t refOff =
                    annotationRefListOff(method.parameterAnnotations);
                if (refOff) paramEntries.emplace_back(methodIdx, refOff);
            }
        }
        if (!classSetOff && fieldEntries.empty() && methodEntries.empty() &&
            paramEntries.empty())
            continue;
        std::sort(fieldEntries.begin(), fieldEntries.end());
        std::sort(methodEntries.begin(), methodEntries.end());
        std::sort(paramEntries.begin(), paramEntries.end());
        w.align4();
        if (map.entries.count(0x2006) == 0) map.note(0x2006, w.pos(), 0);
        map.entries[0x2006].first += 1;
        pieces[order].annotationsOff = w.pos();
        w.u32(classSetOff);
        w.u32(static_cast<uint32_t>(fieldEntries.size()));
        w.u32(static_cast<uint32_t>(methodEntries.size()));
        w.u32(static_cast<uint32_t>(paramEntries.size()));
        for (const auto& e : fieldEntries) { w.u32(e.first); w.u32(e.second); }
        for (const auto& e : methodEntries) { w.u32(e.first); w.u32(e.second); }
        for (const auto& e : paramEntries) { w.u32(e.first); w.u32(e.second); }
    }

    // Static values (encoded arrays), trailing defaults trimmed.
    for (size_t order = 0; order < classOrder.size(); ++order) {
        const DexClass& cls = classes[classOrder[order]];
        const std::string selfDesc = detail::classDescriptorOf(cls.binaryName);
        std::vector<const DexField*> statics;
        for (const DexField& field : cls.fields)
            if (field.accessFlags & kAccStatic) statics.push_back(&field);
        std::sort(statics.begin(), statics.end(),
                  [&tables, &selfDesc](const DexField* a, const DexField* b) {
                      return tables.fieldIdx(detail::FieldKey{
                                 selfDesc, a->name, a->type}) <
                             tables.fieldIdx(detail::FieldKey{
                                 selfDesc, b->name, b->type});
                  });
        size_t lastConstant = statics.size();
        while (lastConstant > 0 &&
               !statics[lastConstant - 1]->constantValue)
            --lastConstant;
        if (lastConstant == 0) continue;
        if (map.entries.count(0x2005) == 0) map.note(0x2005, w.pos(), 0);
        map.entries[0x2005].first += 1;
        pieces[order].staticValuesOff = w.pos();
        w.uleb(static_cast<uint32_t>(lastConstant));
        for (size_t i = 0; i < lastConstant; ++i) {
            if (statics[i]->constantValue)
                writeEncodedValue(w, *statics[i]->constantValue, tables);
            else
                writeEncodedValue(w, defaultStaticValue(statics[i]->type),
                                  tables);
        }
    }

    // Debug info items (contiguous section; see annotation
    // note above), then code items in their own section.
    for (size_t order = 0; order < classOrder.size(); ++order) {
        const DexClass& cls = classes[classOrder[order]];
        for (const DexMethod& method : cls.methods) {
            if (method.accessFlags & (kAccNative | kAccAbstract)) continue;
            if (!method.debugPositions.empty()) {
                if (map.entries.count(0x2003) == 0) map.note(0x2003, w.pos(), 0);
                map.entries[0x2003].first += 1;
                pieces[order].debugOffsets[&method] = w.pos();
                detail::MethodDescriptor md = detail::parseMethodDescriptor(
                    method.descriptor, "method");
                w.uleb(method.debugPositions.front().second);
                w.uleb(static_cast<uint32_t>(md.params.size()));
                for (size_t i = 0; i < md.params.size(); ++i) w.uleb(0);
                uint32_t pc = 0;
                int64_t line = method.debugPositions.front().second;
                for (const auto& position : method.debugPositions) {
                    if (position.first > pc) {
                        w.u8(0x01);  // DBG_ADVANCE_PC
                        w.uleb(position.first - pc);
                        pc = position.first;
                    }
                    if (static_cast<int64_t>(position.second) != line) {
                        w.u8(0x02);  // DBG_ADVANCE_LINE
                        w.sleb(static_cast<int32_t>(
                            static_cast<int64_t>(position.second) - line));
                        line = position.second;
                    }
                    w.u8(0x0E);  // special: pc +0, line +0
                }
                w.u8(0x00);  // DBG_END_SEQUENCE
            }
        }
    }
    // Volume3: byte-identical code items share one offset
    // (DEX format: class_data code_off is just an offset; the
    // map list counts emitted items, not methods). The empty
    // event stubs a peer class carries are the common case.
    std::map<std::string, uint32_t> codeItemOffsets;
    for (size_t order = 0; order < classOrder.size(); ++order) {
        const DexClass& cls = classes[classOrder[order]];
        for (const DexMethod& method : cls.methods) {
            if (method.accessFlags & (kAccNative | kAccAbstract)) continue;
            uint32_t debugOff = 0;
            auto debugIt = pieces[order].debugOffsets.find(&method);
            if (debugIt != pieces[order].debugOffsets.end())
                debugOff = debugIt->second;
            std::vector<uint16_t> code = method.code;
            for (const DexRefFixup& fixup : method.fixups) {
                uint32_t idx = 0;
                switch (fixup.kind) {
                    case DexRefFixup::Kind::String:
                        idx = tables.stringIdx(fixup.name);
                        break;
                    case DexRefFixup::Kind::Type:
                        idx = tables.typeIdx(fixup.descriptor);
                        break;
                    case DexRefFixup::Kind::Field:
                        idx = tables.fieldIdx(detail::FieldKey{
                            fixup.owner, fixup.name, fixup.descriptor});
                        break;
                    case DexRefFixup::Kind::Method:
                        idx = tables.methodIdx(detail::MethodKey{
                            fixup.owner, fixup.name, fixup.descriptor});
                        break;
                }
                uint32_t at = fixup.codeUnitOffset;
                bool jumbo = fixup.kind == DexRefFixup::Kind::String &&
                             at >= 1 && (code[at - 1] & 0xFF) == 0x1B;
                if (jumbo) {
                    if (at + 1 >= code.size())
                        detail::fail("const-string/jumbo fixup at end of "
                                     "code in " +
                                     cls.binaryName + "." + method.name);
                    code[at] = static_cast<uint16_t>(idx);
                    code[at + 1] = static_cast<uint16_t>(idx >> 16);
                } else {
                    if (idx > 0xFFFF)
                        detail::fail("reference index " +
                                     std::to_string(idx) +
                                     " does not fit a u16 operand in " +
                                     cls.binaryName + "." + method.name +
                                     " (use const-string/jumbo)");
                    code[at] = static_cast<uint16_t>(idx);
                }
            }

            // Serialize into a side buffer first so identical
            // items dedup by exact bytes (header, insns, tries,
            // handler list, debug offset all included).
            Writer item;
            item.u16(method.registersSize);
            item.u16(method.insSize);
            item.u16(method.outsSize);
            // Normalize possibly nested/overlapping try ranges into
            // disjoint segments: at each boundary segment the handler
            // list is every covering entry in model order (first
            // handler per type wins, first catch-all wins).
            std::vector<DexTry> normalized;
            {
                std::vector<uint32_t> bounds;
                for (const DexTry& t : method.tries) {
                    bounds.push_back(t.startAddress);
                    bounds.push_back(t.endAddress);
                }
                std::sort(bounds.begin(), bounds.end());
                bounds.erase(std::unique(bounds.begin(), bounds.end()),
                             bounds.end());
                for (size_t i = 0; i + 1 < bounds.size(); ++i) {
                    DexTry seg;
                    seg.startAddress = bounds[i];
                    seg.endAddress = bounds[i + 1];
                    for (const DexTry& t : method.tries) {
                        if (t.startAddress > seg.startAddress ||
                            t.endAddress < seg.endAddress)
                            continue;
                        for (const auto& h : t.handlers) {
                            bool seen = false;
                            for (const auto& existing : seg.handlers)
                                if (existing.first == h.first) seen = true;
                            if (!seen) seg.handlers.push_back(h);
                        }
                        if (!seg.catchAllAddress && t.catchAllAddress)
                            seg.catchAllAddress = t.catchAllAddress;
                    }
                    if (seg.handlers.empty() && !seg.catchAllAddress)
                        continue;
                    if (!normalized.empty() &&
                        normalized.back().endAddress == seg.startAddress &&
                        normalized.back().handlers == seg.handlers &&
                        normalized.back().catchAllAddress ==
                            seg.catchAllAddress) {
                        normalized.back().endAddress = seg.endAddress;
                    } else {
                        normalized.push_back(std::move(seg));
                    }
                }
            }
            std::vector<const DexTry*> tries;
            for (const DexTry& t : normalized) tries.push_back(&t);
            if (tries.size() > 0xFFFF)
                detail::fail("too many try blocks in " + cls.binaryName +
                             "." + method.name);
            item.u16(static_cast<uint32_t>(tries.size()));
            item.u32(debugOff);
            item.u32(static_cast<uint32_t>(code.size()));
            for (uint16_t unit : code) item.u16(unit);
            if (!tries.empty()) {
                if (code.size() % 2) item.u16(0);
                // Handler list bytes first, to compute handler offsets.
                Writer handlers;
                std::vector<uint32_t> handlerOffsets;
                handlers.uleb(static_cast<uint32_t>(tries.size()));
                for (const DexTry* t : tries) {
                    handlerOffsets.push_back(handlers.pos());
                    int32_t count = static_cast<int32_t>(t->handlers.size());
                    handlers.sleb(t->catchAllAddress ? -count : count);
                    for (const auto& handler : t->handlers) {
                        handlers.uleb(tables.typeIdx(handler.first));
                        handlers.uleb(handler.second);
                    }
                    if (t->catchAllAddress) handlers.uleb(*t->catchAllAddress);
                }
                for (size_t i = 0; i < tries.size(); ++i) {
                    uint32_t insnCount =
                        tries[i]->endAddress - tries[i]->startAddress;
                    if (insnCount > 0xFFFF)
                        detail::fail("try range too large in " +
                                     cls.binaryName + "." + method.name);
                    if (handlerOffsets[i] > 0xFFFF)
                        detail::fail("handler list too large in " +
                                     cls.binaryName + "." + method.name);
                    item.u32(tries[i]->startAddress);
                    item.u16(insnCount);
                    item.u16(handlerOffsets[i]);
                }
                item.raw(handlers.bytes.data(), handlers.bytes.size());
            }
            std::string key(
                reinterpret_cast<const char*>(item.bytes.data()),
                item.bytes.size());
            auto dup = codeItemOffsets.find(key);
            if (dup != codeItemOffsets.end()) {
                pieces[order].codeOffsets[&method] = dup->second;
            } else {
                w.align4();
                if (map.entries.count(0x2001) == 0)
                    map.note(0x2001, w.pos(), 0);
                map.entries[0x2001].first += 1;
                pieces[order].codeOffsets[&method] = w.pos();
                codeItemOffsets[std::move(key)] = w.pos();
                w.raw(item.bytes.data(), item.bytes.size());
            }
        }
    }

    // Class data.
    for (size_t order = 0; order < classOrder.size(); ++order) {
        const DexClass& cls = classes[classOrder[order]];
        if (cls.fields.empty() && cls.methods.empty()) continue;
        const std::string selfDesc = detail::classDescriptorOf(cls.binaryName);
        auto fieldIdxOf = [&tables, &selfDesc](const DexField& f) {
            return tables.fieldIdx(
                detail::FieldKey{selfDesc, f.name, f.type});
        };
        auto methodIdxOf = [&tables, &selfDesc](const DexMethod& m) {
            return tables.methodIdx(
                detail::MethodKey{selfDesc, m.name, m.descriptor});
        };
        std::vector<const DexField*> staticFields, instanceFields;
        for (const DexField& f : cls.fields)
            (f.accessFlags & kAccStatic ? staticFields : instanceFields)
                .push_back(&f);
        std::vector<const DexMethod*> directMethods, virtualMethods;
        for (const DexMethod& m : cls.methods)
            (isDirectMethod(m) ? directMethods : virtualMethods).push_back(&m);
        auto byFieldIdx = [&](const DexField* a, const DexField* b) {
            return fieldIdxOf(*a) < fieldIdxOf(*b);
        };
        auto byMethodIdx = [&](const DexMethod* a, const DexMethod* b) {
            return methodIdxOf(*a) < methodIdxOf(*b);
        };
        std::sort(staticFields.begin(), staticFields.end(), byFieldIdx);
        std::sort(instanceFields.begin(), instanceFields.end(), byFieldIdx);
        std::sort(directMethods.begin(), directMethods.end(), byMethodIdx);
        std::sort(virtualMethods.begin(), virtualMethods.end(), byMethodIdx);

        if (map.entries.count(0x2000) == 0) map.note(0x2000, w.pos(), 0);
        map.entries[0x2000].first += 1;
        pieces[order].classDataOff = w.pos();
        w.uleb(static_cast<uint32_t>(staticFields.size()));
        w.uleb(static_cast<uint32_t>(instanceFields.size()));
        w.uleb(static_cast<uint32_t>(directMethods.size()));
        w.uleb(static_cast<uint32_t>(virtualMethods.size()));
        auto writeFields = [&](const std::vector<const DexField*>& fields) {
            uint32_t prev = 0;
            for (const DexField* f : fields) {
                uint32_t idx = fieldIdxOf(*f);
                w.uleb(idx - prev);
                w.uleb(f->accessFlags);
                prev = idx;
            }
        };
        auto writeMethods = [&](const std::vector<const DexMethod*>& methods) {
            uint32_t prev = 0;
            for (const DexMethod* m : methods) {
                uint32_t idx = methodIdxOf(*m);
                w.uleb(idx - prev);
                w.uleb(m->accessFlags);
                auto it = pieces[order].codeOffsets.find(m);
                w.uleb(it == pieces[order].codeOffsets.end() ? 0 : it->second);
                prev = idx;
            }
        };
        writeFields(staticFields);
        writeFields(instanceFields);
        writeMethods(directMethods);
        writeMethods(virtualMethods);
    }

    // ---- class defs ---------------------------------------------------
    for (size_t order = 0; order < classOrder.size(); ++order) {
        const DexClass& cls = classes[classOrder[order]];
        uint32_t at = classDefPatches[order];
        w.patchU32(at + 0, tables.typeIdx(detail::classDescriptorOf(cls.binaryName)));
        w.patchU32(at + 4, cls.accessFlags);
        w.patchU32(at + 8,
                   cls.superName.empty()
                       ? kNoIndex
                       : tables.typeIdx(detail::classDescriptorOf(cls.superName)));
        uint32_t interfacesOff = 0;
        if (!cls.interfaces.empty()) {
            std::vector<uint16_t> list;
            for (const std::string& iface : cls.interfaces)
                list.push_back(static_cast<uint16_t>(tables.typeIdx(
                    detail::classDescriptorOf(iface))));
            std::sort(list.begin(), list.end());
            interfacesOff = typeListOffsets[list];
        }
        w.patchU32(at + 12, interfacesOff);
        w.patchU32(at + 16,
                   cls.sourceFile.empty()
                       ? kNoIndex
                       : tables.stringIdx(cls.sourceFile));
        w.patchU32(at + 20, pieces[order].annotationsOff);
        w.patchU32(at + 24, pieces[order].classDataOff);
        w.patchU32(at + 28, pieces[order].staticValuesOff);
    }

    // ---- map list -----------------------------------------------------
    w.align4();
    uint32_t mapOff = w.pos();
    map.note(0x1000, mapOff);
    w.u32(static_cast<uint32_t>(map.entries.size()));
    // map_list entries are sorted by offset, not by type code.
    std::vector<std::pair<uint16_t, std::pair<uint32_t, uint32_t>>> mapList(
        map.entries.begin(), map.entries.end());
    std::sort(mapList.begin(), mapList.end(),
              [](const auto& a, const auto& b) {
                  return a.second.second < b.second.second;
              });
    for (const auto& entry : mapList) {
        w.u16(entry.first);
        w.u16(0);
        w.u32(entry.second.first);
        w.u32(entry.second.second);
    }

    // ---- header -------------------------------------------------------
    uint32_t fileSize = w.pos();
    std::memcpy(w.bytes.data(), "dex\n038\0", 8);
    w.patchU32(32, fileSize);
    w.patchU32(36, 0x70);
    w.patchU32(40, 0x12345678u);
    w.patchU32(44, 0);  // link_size
    w.patchU32(48, 0);  // link_off
    w.patchU32(52, mapOff);
    w.patchU32(56, static_cast<uint32_t>(tables.strings.size()));
    w.patchU32(60, stringIdsOff);
    w.patchU32(64, static_cast<uint32_t>(tables.types.size()));
    w.patchU32(68, typeIdsOff);
    w.patchU32(72, static_cast<uint32_t>(tables.protos.size()));
    w.patchU32(76, protoIdsOff);
    w.patchU32(80, static_cast<uint32_t>(tables.fields.size()));
    w.patchU32(84, fieldIdsOff);
    w.patchU32(88, static_cast<uint32_t>(tables.methods.size()));
    w.patchU32(92, methodIdsOff);
    w.patchU32(96, static_cast<uint32_t>(classes.size()));
    w.patchU32(100, classDefsOff);
    w.patchU32(104, fileSize - dataOff);
    w.patchU32(108, dataOff);
    std::array<uint8_t, 20> signature =
        sha1(w.bytes.data() + 32, fileSize - 32);
    std::memcpy(w.bytes.data() + 12, signature.data(), 20);
    w.patchU32(8, adler32(w.bytes.data() + 12, fileSize - 12));

    DexFile file;
    file.bytes = std::move(w.bytes);
    for (size_t index : classOrder)
        file.classNames.push_back(classes[index].binaryName);
    file.refs.strings = static_cast<uint32_t>(tables.strings.size());
    file.refs.types = static_cast<uint32_t>(tables.types.size());
    file.refs.protos = static_cast<uint32_t>(tables.protos.size());
    file.refs.fields = static_cast<uint32_t>(tables.fields.size());
    file.refs.methods = static_cast<uint32_t>(tables.methods.size());
    file.refs.classes = static_cast<uint32_t>(classes.size());
    return file;
}

}  // namespace aster::dex
