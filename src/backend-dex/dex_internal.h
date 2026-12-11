// P4 backend-dex internal shared pieces: descriptor parsing, UTF-8
// handling, and the reference collection that countDexRefs, the
// multidex partitioner and the emitter all share, so the counted
// tables and the emitted tables cannot drift apart. Implementation
// lives in multidex.cpp (collection/count/partition) and dex_emit.cpp
// (emission); this header is not part of the module contract.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "backend-dex/dex_model.h"
#include "common/common.h"

namespace aster::dex::detail {

// ---- descriptors ----------------------------------------------------
// Type descriptors: primitive letter, L<binary-name>;, or [ prefix(es).
// Method descriptors: '(' params ')' return.

bool isPrimitiveDescriptor(const std::string& desc);
bool isReferenceDescriptor(const std::string& desc);  // L...; or array

// Validate one type descriptor occupying the whole string.
// allowVoid permits "V" (method return position only).
void validateTypeDescriptor(const std::string& desc, bool allowVoid,
                            const std::string& what);
// Validate a class descriptor: exactly L<binary-name>;
void validateClassDescriptor(const std::string& desc,
                             const std::string& what);
// Validate a binary name in slash form (no leading/trailing slash, no
// empty segment, no '.', ';' or '[').
void validateBinaryName(const std::string& name, const std::string& what);

struct MethodDescriptor {
    std::string returnType;
    std::vector<std::string> params;
};
MethodDescriptor parseMethodDescriptor(const std::string& desc,
                                       const std::string& what);

// Shorty character for one type descriptor ('L' for reference/array).
char shortyChar(const std::string& desc);
std::string shortyOf(const MethodDescriptor& md);

// "com/example/Foo" -> "Lcom/example/Foo;"
std::string classDescriptorOf(const std::string& binaryName);

// ---- UTF-8 ----------------------------------------------------------
// Model strings are UTF-8 (may contain U+0000). Decoding is strict:
// overlong forms, surrogates and values above U+10FFFF are errors.
std::vector<uint32_t> decodeUtf8(const std::string& s,
                                 const std::string& what);
// UTF-16 code units of a model string (DEX string ordering key).
std::vector<uint16_t> utf16Units(const std::string& s,
                                 const std::string& what);
// Modified UTF-8 bytes for string_data_item (U+0000 as 0xC0 0x80,
// supplementary characters as surrogate pairs of 3-byte sequences).
std::string encodeMutf8(const std::string& s, const std::string& what);

// ---- reference collection -------------------------------------------
struct ProtoKey {
    std::string returnType;
    std::vector<std::string> params;
    bool operator<(const ProtoKey& o) const {
        if (returnType != o.returnType) return returnType < o.returnType;
        return params < o.params;
    }
    bool operator==(const ProtoKey& o) const {
        return returnType == o.returnType && params == o.params;
    }
};
struct FieldKey {
    std::string owner;       // class descriptor
    std::string name;
    std::string descriptor;  // field type descriptor
    bool operator<(const FieldKey& o) const {
        if (owner != o.owner) return owner < o.owner;
        if (name != o.name) return name < o.name;
        return descriptor < o.descriptor;
    }
    bool operator==(const FieldKey& o) const {
        return owner == o.owner && name == o.name &&
               descriptor == o.descriptor;
    }
};
struct MethodKey {
    std::string owner;       // class descriptor
    std::string name;
    std::string descriptor;  // method descriptor
    bool operator<(const MethodKey& o) const {
        if (owner != o.owner) return owner < o.owner;
        if (name != o.name) return name < o.name;
        return descriptor < o.descriptor;
    }
    bool operator==(const MethodKey& o) const {
        return owner == o.owner && name == o.name &&
               descriptor == o.descriptor;
    }
};

// Every reference one class contributes to a DEX file's tables.
// collectClassRefs also validates the class model (descriptors,
// duplicates inside the class, code/fixup/try/debug bounds, value
// ranges); anything malformed throws aster::Error.
struct ClassRefs {
    std::set<std::string> strings;
    std::set<std::string> types;  // descriptors
    std::set<ProtoKey> protos;
    std::set<FieldKey> fields;
    std::set<MethodKey> methods;
};
ClassRefs collectClassRefs(const DexClass& cls);

// Duplicate binary names across a class set are a model error.
void validateClassSet(const std::vector<DexClass>& classes);

// Sorted, indexed tables for one DEX file, in DEX规范 order:
// strings by UTF-16 code units, types by string index, protos by
// return type index then parameter type indices, fields/methods by
// class index, name index, then type/proto index.
struct RefTables {
    std::vector<std::string> strings;
    std::map<std::string, uint32_t> stringIndex;
    std::vector<std::string> types;  // descriptors
    std::map<std::string, uint32_t> typeIndex;
    std::vector<ProtoKey> protos;
    std::map<ProtoKey, uint32_t> protoIndex;
    std::vector<FieldKey> fields;
    std::map<FieldKey, uint32_t> fieldIndex;
    std::vector<MethodKey> methods;
    std::map<MethodKey, uint32_t> methodIndex;

    uint32_t stringIdx(const std::string& s) const;
    uint32_t typeIdx(const std::string& desc) const;
    uint32_t protoIdx(const ProtoKey& p) const;
    uint32_t fieldIdx(const FieldKey& f) const;
    uint32_t methodIdx(const MethodKey& m) const;
};
// Validates the whole set and builds the tables. Classes are also
// returned in class_defs order (by class type index) via classOrder
// (indices into the input vector).
RefTables buildRefTables(const std::vector<DexClass>& classes,
                         std::vector<size_t>* classOrder);

[[noreturn]] inline void fail(const std::string& message) {
    throw Error("dex: " + message);
}

}  // namespace aster::dex::detail
