// ELF emission and linking for AArch64 (P1 backend-aarch64): the object
// types and the writer/linker entry points, moved verbatim out of
// src/aster.cpp (no semantic change). Definitions live in linker.cpp.
#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/common.h"
#include "common/ast.h"
#include "backend-aarch64/codegen.h"

namespace aster {

#pragma pack(push,1)
struct Ehdr{unsigned char ident[16];uint16_t type,machine;uint32_t version;uint64_t entry,phoff,shoff;uint32_t flags;uint16_t ehsize,phentsize,phnum,shentsize,shnum,shstrndx;};
struct Phdr{uint32_t type,flags;uint64_t offset,vaddr,paddr,filesz,memsz,align;};
struct Shdr{uint32_t name,type;uint64_t flags,addr,offset,size;uint32_t link,info;uint64_t addralign,entsize;};
struct Sym{uint32_t name;uint8_t info,other;uint16_t shndx;uint64_t value,size;};
#pragma pack(pop)
// One source-level symbol destined for a final image. kind selects the owning section:
// 0 = .text (STT_FUNC), 1 = .data (STT_OBJECT), 2 = .bss (STT_OBJECT), 3 = .rodata (STT_OBJECT),
// 4 = .tdata (STT_TLS), 5 = .tbss (STT_TLS). off is the offset inside
// that section and size becomes st_size (4 for an i32 scalar, 4*length for an i32[length] array).
// For kind 4/5 off is the offset inside the TLS block: for kind 5 it is the
// offset inside the .tbss tail, and the caller supplies tbssBlockOff (the
// tail's offset inside the block) so the value becomes the block offset.
struct OutSym { std::string name; int kind; uint64_t off; uint64_t size; };
// One undefined function import of a dynamic PIE executable
// (linkObjects, interpreter present): the call sites branch to a
// PLT stub the linker appends, the stub loads through this GOT
// slot, and the loader fills the slot from an
// R_AARCH64_JUMP_SLOT relocation naming the undefined .dynsym
// entry. gotVaddr is the slot's link-time virtual address.
struct PieImport { std::string name; uint64_t gotVaddr=0;
    // @外部变量 data import: gotVaddr is the __aster_gat_
    // GOT slot in .data and the relocation is
    // R_AARCH64_GLOB_DAT (1025) naming an undefined OBJECT
    // entry of `size` bytes, instead of a JUMP_SLOT naming
    // a FUNC.
    bool object=false; uint64_t size=0;
    // Thread-local descriptor (gotVaddr is the 16-byte
    // TLSDESC pair in .data, relocation R_AARCH64_TLSDESC
    // 1031): tls=1 is an imported __thread variable
    // (@外部变量 线程局部=真) naming an undefined STT_TLS
    // entry; tls=2 is one of this image's own thread-locals,
    // a defined STT_TLS entry whose st_value is tlsOffset
    // (the offset inside the PT_TLS block) in section kind
    // tlsKind (4=.tdata, 5=.tbss). A defined entry needs no
    // DT_NEEDED of its own.
    int tls=0; uint64_t tlsOffset=0; int tlsKind=0; };
// The internal global-initializer symbol that _start calls, and the symbol each object's
// initializer uses to chain to the next object's initializer in link order (resolution is done
// by linkObjects; a trailing RET is synthesized as __aster_init_end).
inline constexpr const char* kInitSymbol="__aster_init";
inline constexpr const char* kInitNextSymbol="__aster_init_next";
// debugVars (v0.23.32-dev): the function's parameters and locals, for .debug_info.
struct CompiledFunction { std::string name; std::vector<uint32_t> code; std::vector<Codegen::Reloc> relocs; std::vector<Codegen::LineRow> lineRows; std::vector<DebugVar> debugVars;
    uint32_t frameBytes=8192;   // v0.23.77-dev: this function's own frame, for -g's CFI
    uint8_t frameWords=1;       // 1 = the historical single SUB/ADD, 2 = the compact pair
    // v0.23.33-dev: this body's prologue stored X30 at the top of its frame, so
    // an .eh_frame FDE may say where the return address lives. main does not
    // (it exits instead of returning), and neither does a body generated for a
    // shared object, where main is an ordinary function that does return.
    bool preservesRa=false; };
struct ObjectLayout {
    std::vector<uint32_t> ins;
    // Name -> (text offset, size). Lookup-only (never iterated for
    // output order), so a hash table: layoutObject inserts one entry
    // per function (14k on the template full-library build) and the
    // ordered map's string compares were a visible slice of
    // write-object. Duplicate names keep the last entry, as before.
    std::unordered_map<std::string,std::pair<uint64_t,uint64_t>> functions;
    // v0.23.77-dev: each function's own frame size, what its FDE's
    // DW_CFA_def_cfa_offset reports. 8192 for the functions that keep the
    // historical scratch tail; more for one whose frame grew past it
    // (large local arrays, v0.23.84-dev), less for a compacted one.
    std::unordered_map<std::string,uint32_t> frameBytes;
    std::unordered_map<std::string,uint8_t> frameWords;   // 1 or 2 instructions for SUB/ADD
    std::vector<uint8_t> data;
    // P5c: address-valued .data fields (offset is into `data`); the
    // writer emits one RELATIVE (defined) / ABS64 (import) dynamic
    // relocation per entry and writes the link-time address into the
    // file bytes for defined symbols.
    std::vector<DataReloc> dataRelocs;
    std::vector<uint8_t> rodata;
    // v0.23.71-dev: the alignment declared for this object's .rodata, the
    // maximum of every @embed request in it. 1 keeps every pre-existing
    // object byte-identical; writeObject emits it and parseObject/linkObjects
    // already carry it through to the linked image.
    uint64_t rodataAlign=1;
    // v0.23.79-dev (D-05): the TLS block's alignment — the maximum @align of
    // its members, never below kTlsBlockAlign. Both .so writers receive it.
    uint64_t tlsAlign=kTlsBlockAlign;
    uint64_t bssSize=0;
    // v0.23.51-dev: the thread-local block, one copy per thread. `tls` globals
    // are laid out here and reached through TPIDR_EL0; the static image carries
    // one block as a PT_TLS segment, so single-threaded programs see it.
    // v0.23.52-dev: the block is two sections, not one. `tls` bytes that are not
    // all zero go in .tdata (kind 4), which occupies file bytes; zero-initialized
    // ones go in .tbss (kind 5), which occupies only address space — exactly the
    // .data/.bss split, applied to the per-thread block. `tlsSize` is the size of
    // the .tdata part alone; `tbssSize` is the size of the .tbss part, which
    // starts at the block-aligned end of .tdata. PT_TLS reports filesz = tlsSize
    // and memsz = the whole block, so a loader copies the initializers and zeroes
    // the rest — the `p_memsz > p_filesz` contract, verified against libgomp.so
    // (filesz 0x0, memsz 0x88) on this machine.
    std::vector<uint8_t> tls; uint64_t tlsSize=0,tbssSize=0;
    // v0.23.52-dev: where the .tbss part begins inside the block. A global's
    // `offset` is its block offset either way — that is what both access models
    // need — but a relocatable object stores a symbol's value relative to its
    // own section (checked against gcc: `__thread int a = 7; __thread int b;`
    // gives a at 0 in .tdata and b at 0 in .tbss), so emitting `.tbss` symbols
    // is the one place that wants the section-relative form.
    uint64_t tbssBase=0;
    struct GlobalDef { std::string name; int kind; uint64_t offset; uint64_t size; }; // kind 1 = .data, 2 = .bss, 3 = .rodata, 4 = .tdata (TLS), 5 = .tbss (TLS)
    std::vector<GlobalDef> globals;
    // -g: (text byte offset, source line) pairs in ascending address order —
    // one per statement boundary, plus one per function prologue. Empty unless
    // the build asked for line info, in which case nothing below reads it.
    std::vector<std::pair<uint64_t,uint32_t>> lineRows;
};
// Both shared-object writers put .text at this offset with a link base of 0,
// so it is the address a linked .so's line table is written against.
struct DebugLineBlob {
    std::vector<uint8_t> bytes;
    std::vector<uint64_t> patchSites;   // byte offset of each 8-byte address field
};
struct DebugInfoBlob {
    std::vector<uint8_t> bytes;
    std::vector<uint8_t> abbrev;
    // An address field in .debug_info: its byte offset, the symbol it means,
    // and how far past that symbol it points. A CU's low_pc is ".text" + 0,
    // a subprogram's its own function, a global's its own object.
    struct Patch { uint64_t offset; std::string symbol; int64_t addend; };
    std::vector<Patch> patches;
};
struct EhFrameBlob {
    std::vector<uint8_t> bytes;
    // A pcrel sdata4 field: its byte offset in `bytes`, the symbol it means and
    // how far past that symbol it points. The value to write is
    // (symbol + addend) - (the section's address + offset).
    struct Patch { uint64_t offset; std::string symbol; int64_t addend; };
    std::vector<Patch> patches;
    // Where each FDE starts, in the same order as `patches` — what a
    // .eh_frame_hdr row has to name, and the only part of an FDE a writer that
    // did not build it can still recover from the bytes.
    std::vector<uint64_t> fdeOffsets;
};
// Relocation bookkeeping shared by the executable linker and the shared-object writer.
struct LinkPending { uint64_t patch; std::string symbol; int64_t addend; uint32_t type; size_t inputIndex=0; };
struct SoExport { std::string name; uint64_t offset=0, size=0; };
// Anti-tamper encoding (2026-12-19): formal (release) .t
// packages diversify the native image at link time --
// equivalent instruction encodings, XOR-encoded immediates
// restored at run time, and a rotated function/data layout
// -- while debug packages ship the plain encoding. Every
// transform is semantics-preserving and same-size except the
// XOR restore instruction inserted per encoded immediate.
// `mapping` asks for the side mapping text (original vs
// final offsets) in either mode, for crash localisation.
struct AntiTamperOptions {
    bool enabled=false;
    uint64_t seed=0;
    bool mapping=false;
    bool formal=false;  // mapping mode label (release/debug)
};
struct AntiTamperReport {
    bool enabled=false;
    uint64_t seed=0;
    size_t equivSites=0;   // all equivalent-encoding rewrites
    size_t sturSites=0;    // scaled store -> unscaled store
    size_t movSites=0;     // MOV reg -> ADD/EOR/SUB reg,#0 form
    size_t pairSites=0;    // STP/LDP -> STNP/LDNP
    size_t movzSites=0;    // MOVZ W -> MOVZ X
    size_t xorSites=0;     // XOR-encoded immediates
    size_t layoutMoved=0;  // functions whose rank changed
    size_t dataMoved=0;    // data/bss globals whose slot changed
    std::string mapping;   // mapping text, when requested
};
struct SoDynSpec {
    std::string soname;                            // DT_SONAME string (empty = no DT_SONAME)
    std::vector<std::string> needed;               // DT_NEEDED library names, in order
    std::vector<SoExport> exports;                 // defined functions, with .text offsets
    // Defined functions kept out of .dynsym (export restriction,
    // deep-gc 2026-12-13): internal calls, callback-table GOT
    // slots and data relocations still resolve against them, but
    // the loader cannot look them up by name. Empty = every
    // defined function is exported (historical shape).
    std::vector<SoExport> hiddenFuncs;
    std::vector<ObjectLayout::GlobalDef> globals;   // defined objects (kind 1 = .data, 2 = .bss)
    // When restrictGlobals is set, only globals named here enter
    // .dynsym; the rest keep their GOT slot (addressing is
    // unchanged) but no dynamic name. TLS globals always enter
    // (the TLSDESC relocation binds by dynsym index).
    bool restrictGlobals=false;
    std::set<std::string> exportedGlobals;
    // GOT relaxation (runtime-gc 2026-12-13): when set, a defined
    // global / address-taken function that is NOT exported (hidden
    // by the export restriction, so no other object can interpose
    // it) gets no GOT slot and no RELATIVE relocation; its
    // ADRP+ADD+LDR address sequence is retargeted at the symbol
    // itself and the LDR becomes a NOP (the writer validates the
    // exact triple shape and fails closed on any other shape).
    // Exported definitions and imports keep their slots, so
    // interposition semantics for the dynamic surface are
    // unchanged. linkSharedObjects sets this exactly when an
    // export restriction is in force; every other path keeps the
    // historical slot-per-global layout byte for byte.
    bool relaxGot=false;
    std::vector<std::string> importFuncs;          // undefined functions, called through .plt
    std::vector<std::string> importObjects;        // undefined objects, addressed through .got
    // Undefined thread-locals (@外部变量 线程局部=真): a
    // 16-byte TLSDESC descriptor pair in .got plus an
    // R_AARCH64_TLSDESC naming an undefined STT_TLS entry,
    // addressed through gatTlsSymbol(name).
    std::vector<std::string> importTlsObjects;
    std::vector<std::string> funcAddrRefs;         // defined functions referenced by address (callback tables)
    std::vector<uint8_t> data;
    // P5c: address-valued .data fields (offset is into `data`).
    std::vector<DataReloc> dataRelocs;
    std::vector<uint8_t> rodata;
    // v0.23.71-dev: the alignment declared for .rodata, carried from the
    // source object (build-so) or from the merged inputs (link-so).
    uint64_t rodataAlign=1;
    // v0.23.76-dev: the merged TLS block's alignment, carried from the input
    // objects (link-so) or left at the default (build-so). PT_TLS p_align and
    // the .tdata/.tbss sh_addralign must agree with the address they are laid
    // out at; the old writer hardcoded 16 and silently downgraded a 32.
    uint64_t tlsAlign=kTlsBlockAlign;
    // v0.23.52-dev: the thread-local block. `tls` is its .tdata bytes (empty when
    // every thread-local is zero-initialized); `tbssSize` is the .tbss tail, which
    // owns no file bytes. Which globals are thread-local travels in `globals` as
    // kind 4 (.tdata) / kind 5 (.tbss) and the writer separates them out.
    std::vector<uint8_t> tls; uint64_t tbssSize=0;
    // v0.23.82-dev: --strip omits the source-level .symtab/.strtab pair from
    // the shared object (release shape; the loader binds through .dynsym).
    bool stripSymtab=false;
    // -g: already-relocated .debug_line bytes for the whole image.
    std::vector<uint8_t> debugLine;
    // v0.23.32-dev: .debug_info, its abbreviation table, and the addresses in
    // it — resolved here, because only this writer knows where each segment
    // lands in a shared object.
    std::vector<uint8_t> debugInfo,debugAbbrev;
    std::vector<DebugInfoBlob::Patch> debugInfoPatches;
    // v0.23.33-dev: .eh_frame and the same question again — every FDE's address
    // is a displacement from itself, so it can only be written here. The FDE
    // table for .eh_frame_hdr names its function rather than its address,
    // because the two are resolved together.
    std::vector<uint8_t> ehFrame;
    std::vector<EhFrameBlob::Patch> ehFramePatches;
    std::vector<std::pair<std::string,uint64_t>> ehFrameFdes;
    uint64_t bssSize=0;
    int64_t initOffset=-1;                         // offset of __aster_init inside .text, or -1
    // NOP compaction (2026-12-14): .text offsets of NOPs the gc
    // weak patcher left behind (MOVZ X16,#0 / NOP [/ NOP]), in
    // merged-text coordinates. Under relaxGot the writer also
    // removes the LDR of every relaxed ADRP/ADD/LDR triple and
    // these NOPs, fixing every PC-relative branch by full decode;
    // a site that is not a NOP, or any PC-relative shape the
    // fixer does not model, fails the link closed. Empty on
    // every non-gc path, and compaction only runs under
    // relaxGot, so historical output is byte-identical.
    std::vector<uint64_t> removableNops;
    // Compact ELF layout (R8 slim, 2026-12-14): the release
    // shape (export restriction + strip, no debug/eh_frame)
    // packs .text right after the program headers instead of
    // on its own page, rides .rodata in the executable PT_LOAD
    // instead of a page-aligned read-only one, drops the SysV
    // .hash (DT_GNU_HASH alone; bionic has supported it since
    // API 23 and minSdk is 26) and the GNU version sections
    // (imports were already unversioned; exports become
    // unversioned too), and stops the writable PT_LOAD's file
    // size at .dynamic instead of padding the RELRO page out
    // to its end in the file (memsz unchanged; the loader
    // zero-fills the tail). Size-next (2026-12-18) adds APS2
    // packed relocations (DT_ANDROID_RELA, JUMP_SLOTs included)
    // inside the plain tables' reservation. The two-entry
    // section table that shipped with it was device-rejected
    // by bionic (invalid e_shstrndx, NX789J SDK 36,
    // 2026-12-18) and reverted: the full section table and
    // .shstrtab stay. Device-gated in check-gc-sections
    // section 37. Every
    // other path keeps the historical layout byte for byte.
    bool compactLayout=false;
    // Anti-tamper (2026-12-19): linkSharedObjects performs the
    // layout rotation and XOR-immediate insertion on the merged
    // image and hands the writer these fields; the writer then
    // applies the equivalent-encoding rewrites after NOP
    // compaction (so its peepholes still see the canonical
    // scaled forms) and builds the mapping text from the final
    // offsets. mappingOriginal is name -> (kind, offset) in the
    // pre-transform merged image. All empty/false on every
    // non-anti-tamper path, keeping those bytes identical.
    bool antiTamperEnabled=false;
    uint64_t antiTamperSeed=0;
    size_t antiXorSites=0;
    size_t antiLayoutMoved=0;
    size_t antiDataMoved=0;
    bool mappingRequested=false;
    bool mappingFormal=false;
    std::map<std::string,std::pair<int,uint64_t>> mappingOriginal;
};

bool exprYieldsPtr(const Expr& e,const FlatStrMap<char>& ptrReturnFns,const FlatStrMap<char>& arrayNames);

// frameInfo=false skips the frameBytes/frameWords tables (only
// encodeEhFrame reads them; the object writers and the in-memory
// link unit do not, and 14k hash inserts per build are not free).
ObjectLayout layoutObject(const std::vector<CompiledFunction>& funcs,const std::vector<Global>& globals,bool frameInfo=true);

DebugLineBlob encodeDebugLine(const std::vector<std::pair<uint64_t,uint32_t>>& rowsIn,
                                     uint64_t textSize,
                                     const std::string& compDir,
                                     const std::string& fileName);

DebugInfoBlob encodeDebugInfo(const ObjectLayout& L,
                                     const std::vector<CompiledFunction>& funcs,
                                     const std::vector<Function>& srcFuncs,
                                     const std::vector<Global>& globals,
                                     const std::string& compDir,
                                     const std::string& fileName);

EhFrameBlob encodeEhFrame(const ObjectLayout& L,const std::vector<CompiledFunction>& funcs);

std::vector<std::pair<std::string,uint64_t>> ehFrameFdeList(const EhFrameBlob& ef);

void writeElfBytes(const std::string& path,const std::vector<uint8_t>& text,uint64_t entryOffset,
                   const std::vector<uint8_t>& data,uint64_t bssSize,uint64_t base=0x400000,uint16_t etype=2,
                   const std::vector<OutSym>& symbols={},uint64_t dataAlign=4,uint64_t bssAlign=4,
                   const std::vector<uint8_t>& rodata={},uint64_t rodataAlign=1,
                   const std::vector<uint8_t>& debugLine={},
                   const std::vector<uint8_t>& debugInfo={},const std::vector<uint8_t>& debugAbbrev={},
                   const std::vector<uint8_t>& ehFrame={},
                   const std::vector<std::pair<uint64_t,uint64_t>>& ehFramePatches={},
                   const std::vector<std::pair<uint64_t,uint64_t>>& ehFrameFdes={},
                   // v0.23.51-dev: the thread-local block and its link-time
                   // virtual address. tlsVaddr is the base of the PT_TLS image;
                   // the .tdata section is placed at file offset (tlsVaddr-base)
                   // inside the data PT_LOAD so a single thread sees one copy.
                   // v0.23.52-dev: tbssSize is the zero-initialized tail of the
                   // block. It owns no file bytes — PT_TLS reports it as the
                   // part of p_memsz that lies past p_filesz, and the kernel
                   // zeroes it when it maps the PT_LOAD (there is no loader in
                   // a static image to do it).
                   const std::vector<uint8_t>& tls={},uint64_t tlsVaddr=0,uint64_t tlsAlign=16,uint64_t tbssSize=0,
                   // v0.23.54-dev: page size for the loadable segments. 4096 is the
                   // historical (and default) value; 16384 is required so an app with
                   // targetSdk >= 35 loads on Android 15+ 16 KB-page devices (the
                   // dynamic linker rejects a LOAD segment whose p_align or vaddr/offset
                   // is not page-aligned). The ADRP relocation math stays 4 KB-granular
                   // (its immediate is scaled by 4096 in the encoding), and 16 KB is a
                   // superset of 4 KB, so no codegen changes. Default 4096 keeps every
                   // emitted byte identical to before.
                   uint64_t pageSize=4096,
                   // Android terminal PIE: non-empty interp (e.g.
                   // "/system/bin/linker64") requires ET_DYN at base 0 and
                   // adds PT_PHDR/PT_INTERP/PT_DYNAMIC plus a minimal
                   // .dynsym/.dynstr/.gnu.hash in the header page, which
                   // is what bionic's linker needs to load the image
                   // directly. Empty (default) keeps bytes identical.
                   const std::string& interp={},
                   // R_AARCH64_RELATIVE relocations for a dynamic PIE:
                   // (slot vaddr, target vaddr) pairs, emitted as
                   // .rela.dyn in its own PT_LOAD with DT_RELA* tags.
                   // The interpreter applies them; a static PIE's
                   // self-relocation stub (linkObjects) does.
                   const std::vector<std::pair<uint64_t,uint64_t>>& pieRelocs={},
                   // Emit the PT_PHDR/PT_DYNAMIC surface even with no
                   // interpreter (static PIE). Default off: bytes
                   // identical for every pre-existing caller.
                   bool dynamicSurface=false,
                   // Undefined function imports (dynamic PIE with an
                   // interpreter only): each becomes an undefined
                   // GLOBAL FUNC .dynsym entry plus an
                   // R_AARCH64_JUMP_SLOT relocation for its GOT
                   // slot, bound eagerly (DT_BIND_NOW) so no lazy
                   // PLT resolver is needed. pieNeeded names the
                   // DT_NEEDED libraries providing them, in order.
                   // Empty (default) keeps bytes identical: no
                   // DT_NEEDED, null-only .dynsym as before.
                   const std::vector<PieImport>& pieImports={},
                   const std::vector<std::string>& pieNeeded={});

void writeObject(const std::string& path,const std::vector<CompiledFunction>& funcs,const std::vector<Global>& globals,bool pic=false,
                 const DebugLineBlob& debugLine=DebugLineBlob{},const DebugInfoBlob& debugInfo=DebugInfoBlob{},
                 const EhFrameBlob& ehFrame=EhFrameBlob{});

// In-memory program object (2026-12-16): build the link unit
// linkSharedObjects would have parsed out of the ET_REL file
// writeObject(funcs, globals, pic) emits, without serialising the
// object to disk and parsing it back. On the template full-library
// edit build that round trip was write-object ~0.5-1.1 s (14k
// functions / 34k globals through ordered-map symbol tables, a
// multi-MB file write) plus ~0.3 s of link-parse-objects on the
// first joint link, for a file no other consumer reads. The
// constructed unit mirrors writeObject+parseObject field for
// field (section indices, symbol order incl. the sorted undefined
// tail, relocation order, alignment defaults) and re-checks the
// shapes parseObject rejects, so a unit it would have refused
// still fails closed here and the linked bytes cannot change.
// No debug/eh_frame blobs: callers that need them keep the file
// path. The unit is registered in the resident link-unit cache
// under `key` (a caller content key; empty generates a unique
// process-local one) and the key is returned for
// linkSharedObjects' objectKeys. Registering an existing key is
// a no-op returning it: the key is the caller's content identity,
// exactly as for a parsed object.
std::string registerInMemoryObject(const std::vector<CompiledFunction>& funcs,
                                   const std::vector<Global>& globals,
                                   bool pic,
                                   const std::string& key);

void writeSharedObject(const std::string& path,std::vector<uint8_t>& text,
                       const std::vector<LinkPending>& pending,const std::vector<SoExport>& exports,
                       const std::vector<uint8_t>& data,uint64_t bssSize,
                       const std::vector<ObjectLayout::GlobalDef>& globalsIn,int64_t initOffset=-1,
                       const DebugLineBlob& debugLine=DebugLineBlob{},
                       const DebugInfoBlob& debugInfo=DebugInfoBlob{},
                       const std::vector<uint8_t>& ehFrame={},
                       const std::vector<EhFrameBlob::Patch>& ehFramePatches={},
                       const std::vector<std::pair<std::string,uint64_t>>& ehFrameFdes={},
                       // v0.23.52-dev: the thread-local block. `tls` is the .tdata
                       // bytes (may be empty when every thread-local is
                       // zero-initialized); `tbssSize` is the .tbss tail, which
                       // owns no file bytes at all. The per-variable block offsets
                       // travel inside `globalsIn` as kind 4 (.tdata) and kind 5
                       // (.tbss), the same ObjectLayout entries the object writer
                       // emits, so nothing here has to recompute an offset.
                       const std::vector<uint8_t>& tls={},uint64_t tbssSize=0,
                       // v0.23.54-dev: page size for the loadable segments (see writeElfBytes
                       // for the Android 16 KB reasoning). Default 4096 keeps bytes identical.
                       uint64_t pageSize=4096,
                       // v0.23.79-dev (D-05): the SysV writer used to hardcode
                       // kTlsBlockAlign everywhere; it now receives the block's
                       // real alignment, exactly as the Dyn writer does.
                       uint64_t tlsAlign=kTlsBlockAlign,
                       // P5c: address-valued .data fields (defined symbols
                       // only on this path; it has no imports).
                       const std::vector<DataReloc>& dataRelocs={});

// Returns the number of instructions NOP compaction removed
// (0 unless relaxGot); callers may ignore it.
size_t writeSharedObjectDyn(const std::string& path,std::vector<uint8_t>& text,
                          const std::vector<LinkPending>& pendingIn,SoDynSpec spec,
                          // v0.23.54-dev: page size for the loadable segments (see writeElfBytes
                          // for the Android 16 KB reasoning). Default 4096 keeps bytes identical.
                          uint64_t pageSize=4096,
                          // Anti-tamper report out (equivalent-encoding
                          // counts + mapping text); null keeps the
                          // historical call shape.
                          AntiTamperReport* antiReport=nullptr);

void linkObjects(const std::vector<std::string>& inputs,const std::string& output,uint64_t base=0x400000,uint16_t etype=2,
                  // v0.23.54-dev: page size for the loadable segments (see writeElfBytes
                  // for the Android 16 KB reasoning). Default 4096 keeps bytes identical.
                  uint64_t pageSize=4096,bool gcSections=false,bool verbose=false,
                  const std::vector<std::string>& gcKeep={},
                  const std::vector<std::string>& gcWeak={},
                  // Non-empty: dynamic PIE for a named interpreter
                  // (Android "/system/bin/linker64"); see writeElfBytes.
                  const std::string& interp={},
                  // Dynamic PIE surface + RELATIVE relocations for
                  // address-valued .data fields. With an interpreter
                  // the linker applies them; without one (static
                  // PIE) a self-relocation entry stub does.
                  bool dynamicPie=false,
                  // Explicit import libraries (@外部函数 declared
                  // library names): undefined symbol -> DT_NEEDED
                  // library, overriding the ndkLibraryFor
                  // derivation for that symbol. Only symbols that
                  // survive gc and actually become PLT imports
                  // contribute a DT_NEEDED entry. Empty (default)
                  // keeps bytes identical.
                  const std::map<std::string,std::string>& importLibraries={},
                  // @外部变量 data imports: C symbol ->
                  // declared size in bytes. Its __aster_gat_
                  // slot gets a GOT slot + R_AARCH64_GLOB_DAT
                  // instead of a PLT stub. Empty (default)
                  // keeps bytes identical.
                  const std::map<std::string,uint64_t>& importObjectSizes={},
                  // @外部变量 线程局部=真 imports: C symbol ->
                  // declared size. Its descriptor slot gets a
                  // 16-byte TLSDESC pair + R_AARCH64_TLSDESC
                  // naming an undefined STT_TLS entry instead
                  // of a GLOB_DAT. Empty keeps bytes identical.
                  const std::map<std::string,uint64_t>& importTlsSizes={});

// Outcome of one gc-sections pass, for callers that must fail closed
// when pruning was requested but skipped (build-t-apk): a skipped pass
// pruned nothing, so shipping the result as "gc-sections on" would be
// a silent size lie. skipReason names the shape that bailed out.
struct GcReport {
    bool ran=false;
    bool skipped=false;
    std::string skipReason;
    size_t functionsTotal=0, functionsKept=0, dataTotal=0, dataKept=0;
    size_t dataRelocsTotal=0, dataRelocsKept=0;
    uint64_t textBytesTotal=0, textBytesKept=0;
    // Names of every symbol the pass kept (functions and data).
    // build-t-apk derives its DEX peer roots from the kept
    // p7_register_<i> names, so the report must name them.
    std::set<std::string> keptNames;
    // R0 keep-alive reasons (2026-12-14): for every kept symbol,
    // why it survived -- "root:..." for entry/init/gc-keep roots,
    // else "<parent> via <edge>" naming the first live symbol
    // whose relocation marked it, so a reader can walk the chain
    // back to a root. keepSizes/keepSections give the symbol's
    // byte size and section kind (0 .text, 1 .data, 2 .bss,
    // 3 .rodata, 4 .tdata, 5 .tbss). Duplicate names across
    // objects (private strings) aggregate: sizes sum, first
    // reason wins. Report-only; no codegen reads these.
    std::map<std::string,std::string> keepReasons;
    std::map<std::string,uint64_t> keepSizes;
    std::map<std::string,int> keepSections;
    // Weak symbols (see linkSharedObjects gcWeak) that no strong
    // edge reached and were pruned; their address-taken sites
    // were patched to null.
    std::set<std::string> weakPrunedNames;
    // Instructions NOP compaction removed from .text (relaxed
    // LDRs + weak-patch NOPs); 0 when compaction did not run.
    size_t compactedNops=0;
    // Incremental link units (2026-12-16): input objects whose
    // parsed form + gc graph were reused from the resident
    // cache vs parsed/rebuilt for this link.
    int linkUnitHits=0, linkUnitMisses=0;
    // Anti-tamper outcome of this link (counts + mapping
    // text); rides the joint-link cache with the report so a
    // cache hit still produces the mapping file.
    AntiTamperReport anti;
};

void linkSharedObjects(const std::vector<std::string>& inputs,const std::string& output,
                       const std::string& sonameIn,const std::vector<std::string>& needed,
                       // v0.23.54-dev: page size for the loadable segments (see writeElfBytes
                       // for the Android 16 KB reasoning). Default 4096 keeps bytes identical.
                       // v0.23.82-dev: --gc-sections prunes functions and data
                       // unreachable from ANativeActivity_onCreate/main/
                       // JNI_OnLoad (plus every __aster_init); --strip drops
                       // the source-level .symtab/.strtab from the output.
                       uint64_t pageSize=4096,bool gcSections=false,bool stripSymtab=false,bool verbose=false,
                       const std::vector<std::string>& gcKeep={},GcReport* gcReport=nullptr,
                       // Export restriction: when non-null, only these
                       // defined names enter .dynsym (everything else
                       // is hidden, GOT/addressing unchanged). A name
                       // the link does not define is an error, never
                       // a silently missing export.
                       const std::vector<std::string>* exportOnly=nullptr,
                       // Weak gc symbols (runtime-gc 2026-12-13):
                       // address-taken references (ADRP/ADD GAT
                       // pairs, .rela.data slots) to these names do
                       // not root them. If nothing strong (a
                       // CALL26, a root, __aster_init) reaches one,
                       // it is pruned and each address site is
                       // patched to null (MOVZ X16,0 + NOPs; data
                       // slots zeroed, reloc dropped). The caller
                       // must prove the null is never dereferenced
                       // or registered -- build-t-apk only weakens
                       // carrier handlers whose DEX class/method
                       // is absent from the package, so the
                       // RegisterNatives probe skips them, and the
                       // runtime refuses a null fn_ptr outright.
                       // A site of any other shape skips the whole
                       // pass naming the symbol (fail-closed).
                       const std::vector<std::string>& gcWeak={},
                       // Incremental link (2026-12-16): per-input
                       // content keys for the resident link-unit
                       // cache (parsed object + gc graph). Null
                       // or empty entries parse fresh, exactly
                       // as before; a hit reuses the pristine
                       // unit and cannot change output bytes.
                       const std::vector<std::string>* objectKeys=nullptr,
                       // Anti-tamper encoding for formal packages
                       // (2026-12-19); null/disabled keeps the
                       // historical bytes. The outcome lands in
                       // gcReport->anti when gcReport is given.
                       const AntiTamperOptions* antiTamper=nullptr,
                       // Explicit import libraries (@外部函数
                       // declared library names): undefined symbol
                       // -> DT_NEEDED library, overriding the
                       // ndkLibraryFor derivation for that symbol.
                       // Empty (default) keeps bytes identical.
                       const std::map<std::string,std::string>& importLibraries={},
                       // Compact (APS2 Android packed relocations)
                       // layout opt-out: the release APK shape
                       // keeps it (default); build-t --so passes
                       // false so a plugin/library .so stays
                       // loadable by non-bionic loaders (host
                       // glibc dlopen has no DT_ANDROID_RELA).
                       bool compactLayoutAllowed=true);

std::string baseNameOf(const std::string& p);

uint64_t elfSectionSize(const std::vector<uint8_t>& elf,const char* want);

void dbgPatchAddress(std::vector<uint8_t>& bytes,uint64_t site,uint64_t value);

std::string ndkLibraryFor(const std::string& s);

std::vector<uint8_t> instructionBytes(const std::vector<uint32_t>& ins);

} // namespace aster
