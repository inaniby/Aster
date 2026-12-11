// P4 DEX model: the in-memory class form shared by the carrier
// templates and the binding/D8 converter. Application (.t) classes are
// never represented here for the greeting APK; only carrier classes
// and explicitly converted dependency classes enter a DexClass list.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aster::dex {

struct DexAnnotation;

struct DexValue {
    enum class Kind {
        Null, Bool, Byte, Short, Char, Int, Long, Float, Double,
        String, Type, Field, Method, Enum, Array, Annotation
    };
    Kind kind = Kind::Null;
    int64_t integer = 0;       // Bool/Byte/Short/Char/Int/Long
    uint64_t bits = 0;         // Float (low 32) / Double raw bits
    std::string text;          // String value / Type descriptor
    std::string owner;         // Field/Method/Enum owner descriptor
    std::string name;          // Field/Method/Enum member name
    std::string descriptor;    // Field/Method/Enum descriptor
    std::vector<DexValue> array;
    std::shared_ptr<DexAnnotation> annotation;

    static DexValue null() { return DexValue{}; }
    static DexValue boolean(bool v) {
        DexValue d; d.kind = Kind::Bool; d.integer = v ? 1 : 0; return d;
    }
    static DexValue integerValue(Kind k, int64_t v) {
        DexValue d; d.kind = k; d.integer = v; return d;
    }
    static DexValue string(std::string v) {
        DexValue d; d.kind = Kind::String; d.text = std::move(v); return d;
    }
    static DexValue type(std::string v) {
        DexValue d; d.kind = Kind::Type; d.text = std::move(v); return d;
    }
};

struct DexAnnotation {
    std::string type;  // descriptor, e.g. Ljava/lang/Deprecated;
    std::vector<std::pair<std::string, DexValue>> elements;
    uint8_t visibility = 1;  // 0 build, 1 runtime, 2 system
};

struct DexField {
    std::string name;
    std::string type;  // descriptor
    uint32_t accessFlags = 0;
    std::optional<DexValue> constantValue;
    std::vector<DexAnnotation> annotations;
};

struct DexRefFixup {
    enum class Kind { String, Type, Field, Method };
    Kind kind = Kind::String;
    uint32_t codeUnitOffset = 0;  // offset of the u16 index operand
    std::string owner;            // descriptor for Field/Method
    std::string name;             // member name, or string value for String
    std::string descriptor;       // field type / method descriptor / type
};

struct DexTry {
    uint32_t startAddress = 0;  // code units
    uint32_t endAddress = 0;    // exclusive, code units
    std::vector<std::pair<std::string, uint32_t>> handlers;  // type desc, addr
    std::optional<uint32_t> catchAllAddress;
};

struct DexMethod {
    std::string name;
    std::string descriptor;
    uint32_t accessFlags = 0;
    uint16_t registersSize = 0;
    uint16_t insSize = 0;
    uint16_t outsSize = 0;
    std::vector<uint16_t> code;
    std::vector<DexRefFixup> fixups;
    std::vector<DexTry> tries;
    std::vector<DexAnnotation> annotations;
    std::vector<std::vector<DexAnnotation>> parameterAnnotations;
    std::optional<DexValue> annotationDefault;
    // (code-unit address, source line), ascending; empty = no debug info.
    std::vector<std::pair<uint32_t, uint32_t>> debugPositions;
};

struct DexClass {
    std::string binaryName;  // slash form, e.g. com/example/app/TieDirectActivity
    std::string superName;   // slash form; empty only for java/lang/Object
    std::vector<std::string> interfaces;  // slash form
    uint32_t accessFlags = 0x0001;        // ACC_PUBLIC
    std::string sourceFile;
    std::vector<DexField> fields;
    std::vector<DexMethod> methods;
    std::vector<DexAnnotation> annotations;
    bool carrier = false;  // generated carrier class (not an app/library class)
};

struct DexRefCounts {
    uint32_t strings = 0;
    uint32_t types = 0;
    uint32_t protos = 0;
    uint32_t fields = 0;
    uint32_t methods = 0;
    uint32_t classes = 0;
};

struct DexFile {
    std::vector<uint8_t> bytes;
    std::vector<std::string> classNames;  // binary names, class_defs order
    DexRefCounts refs;
};

}  // namespace aster::dex
