// ELF emission and linking for AArch64 (P1 backend-aarch64): the ELF
// writers, object reader and linkers, moved verbatim out of src/aster.cpp
// (no semantic change). Types and entry points are declared in linker.h.
#include "backend-aarch64/linker.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <deque>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

namespace aster {

// ASTER_TIMING=1 stage timing for the shared-object link
// (diagnostic, off by default; same switch as build-t-apk).
struct LinkTimer {
    bool on = [] {
        const char* e = std::getenv("ASTER_TIMING");
        return e && std::string(e) == "1";
    }();
    std::chrono::steady_clock::time_point last =
        std::chrono::steady_clock::now();
    void mark(const char* stage) {
        if (!on) return;
        auto now = std::chrono::steady_clock::now();
        double ms = std::chrono::duration<double, std::milli>(
                        now - last)
                        .count();
        std::fprintf(stderr,
                     "aster timing: link-%-18s %9.1f ms\n",
                     stage, ms);
        last = now;
    }
};

// Linker-side parallelism (2026-12-16 change-parallel):
// index-addressed fills over the program object (names,
// symbols, relocs) run on worker threads with the same
// contract as build-t-apk's tapkParallelFor -- each item
// writes only its own slot, merges are serial in index
// order, the lowest-index exception is rethrown, and
// ASTER_T_JOBS=1 is the serial control. The linked bytes
// are identical for any job count.
static int linkJobs() {
    static int jobs = [] {
        if (const char* e = std::getenv("ASTER_T_JOBS")) {
            int v = std::atoi(e);
            if (v >= 1) return v > 16 ? 16 : v;
        }
        unsigned hc = std::thread::hardware_concurrency();
        if (hc == 0) return 1;
        return hc > 8 ? 8 : static_cast<int>(hc);
    }();
    return jobs;
}
template <typename Fn>
static void linkParallelFor(size_t n, size_t minPerThread,
                            Fn&& fn) {
    int jobs = linkJobs();
    if (jobs <= 1 || n < minPerThread * 2) {
        for (size_t i = 0; i < n; i++) fn(i);
        return;
    }
    size_t workers = std::min<size_t>(
        static_cast<size_t>(jobs),
        (n + minPerThread - 1) / minPerThread);
    if (workers <= 1) {
        for (size_t i = 0; i < n; i++) fn(i);
        return;
    }
    size_t grain = n / (workers * 32);
    if (grain == 0) grain = 1;
    if (grain > minPerThread) grain = minPerThread;
    std::vector<std::exception_ptr> errors(n);
    std::atomic<size_t> next{0};
    std::atomic<bool> stop{false};
    auto runWorker = [&] {
        for (;;) {
            if (stop.load(std::memory_order_relaxed)) return;
            size_t begin = next.fetch_add(
                grain, std::memory_order_relaxed);
            if (begin >= n) return;
            size_t end = std::min(n, begin + grain);
            for (size_t i = begin; i < end; i++) {
                try {
                    fn(i);
                } catch (...) {
                    errors[i] = std::current_exception();
                    stop.store(true,
                               std::memory_order_relaxed);
                    return;
                }
            }
        }
    };
    std::vector<std::thread> threads;
    threads.reserve(workers - 1);
    for (size_t c = 1; c < workers; c++) {
        try {
            threads.emplace_back(runWorker);
        } catch (...) {
        }
    }
    runWorker();
    for (auto& w : threads) w.join();
    for (auto& e : errors)
        if (e) std::rethrow_exception(e);
}

void initIdent(Ehdr& h,uint16_t type){std::memcpy(h.ident,"\x7f""ELF",4);h.ident[4]=2;h.ident[5]=1;h.ident[6]=1;h.type=type;h.machine=183;h.version=1;h.ehsize=sizeof(Ehdr);}
std::vector<uint8_t> instructionBytes(const std::vector<uint32_t>& ins){
    // The ELF writers already emit packed structs raw, so the host
    // is little-endian like the target; a memcpy replaces four
    // push_backs per instruction on multi-MB program text.
    std::vector<uint8_t> bytes(ins.size()*4);
    if(!ins.empty())std::memcpy(bytes.data(),ins.data(),bytes.size());
    return bytes;
}
std::string elfNameOf(const std::string& n){return n=="main"?std::string("_start"):n;}
struct SymTable { std::vector<Sym> syms; std::string strtab; };
SymTable buildSymbolTable(const std::vector<OutSym>& in,uint64_t textVaddr,uint64_t dataVaddr,uint64_t bssVaddr,
                          uint16_t idxText,uint16_t idxData,uint16_t idxBss,uint64_t rodataVaddr=0,uint16_t idxRodata=0,
                          // v0.23.82-dev (§6.3 ELF-P2-3): the thread-local sections. A TLS
                          // symbol's st_value is its offset inside the TLS block (the
                          // STT_TLS convention, as GNU ld emits it), not a virtual
                          // address — so the caller passes the .tdata/.tbss indices
                          // and the .tbss tail's offset inside the block. A caller
                          // that can pass kind 4/5 must supply them; the .so writers
                          // never pass kind 4/5 (both split TLS globals out before
                          // building their symbol list), so their defaults are inert.
                          uint16_t idxTdata=0,uint16_t idxTbss=0,uint64_t tbssBlockOff=0){
    SymTable t; t.strtab.assign(1,'\0');
    std::map<std::string,uint32_t> seen;
    auto addName=[&](const std::string& n)->uint32_t{auto it=seen.find(n);if(it!=seen.end())return it->second;
        uint32_t o=(uint32_t)t.strtab.size();t.strtab+=n;t.strtab.push_back('\0');seen[n]=o;return o;};
    t.syms.resize(1+in.size());
    for(size_t i=0;i<in.size();++i){const OutSym& s=in[i];Sym& y=t.syms[i+1];
        y.name=addName(s.name);y.other=0;
        if(s.kind==0){y.info=0x12;y.shndx=idxText;y.value=textVaddr+s.off;}
        else if(s.kind==1){y.info=0x11;y.shndx=idxData;y.value=dataVaddr+s.off;}
        else if(s.kind==3){y.info=0x11;y.shndx=idxRodata;y.value=rodataVaddr+s.off;}
        else if(s.kind==4){y.info=0x16;y.shndx=idxTdata;y.value=s.off;}
        else if(s.kind==5){y.info=0x16;y.shndx=idxTbss;y.value=tbssBlockOff+s.off;}
        else{y.info=0x11;y.shndx=idxBss;y.value=bssVaddr+s.off;}
        y.size=s.size;}
    return t;
}
// Fixed-address ET_EXEC: segment 0 is R+X and holds the ELF header, program headers and .text at
// 0x401000. When the program has data, segment 1 is R+W and starts on the next page boundary; a
// zero-filesz PT_LOAD carries .bss when only zero-initialized globals exist.
//
// A source-level .symtab/.strtab pair and the section header table that describes the image are
// appended after the last loaded byte. Nothing that the loader reads moves: the program headers,
// the entry point, every segment's FileSiz/MemSiz/VirtAddr/Flags/Align and all text/data bytes are
// exactly what v0.16.0 produced. Only the previously zero e_shoff/e_shentsize/e_shnum/e_shstrndx
// header fields change, which is what makes the section table reachable.
// v0.23.33-dev: the two encodings .eh_frame is made of — a ULEB128 and a
// little-endian 32-bit field. Defined here, ahead of every ELF writer, because
// an .eh_frame_header is written by the same writers that carry the table.
static void ehUleb(std::vector<uint8_t>& o,uint64_t v){do{uint8_t b=uint8_t(v&0x7fu);v>>=7;if(v)b|=0x80u;o.push_back(b);}while(v);}
static void ehPut32(std::vector<uint8_t>& o,uint32_t v){for(int i=0;i<4;++i)o.push_back(uint8_t(v>>(8*i)));}
void writeElfBytes(const std::string& path,const std::vector<uint8_t>& text,uint64_t entryOffset,
                   const std::vector<uint8_t>& data,uint64_t bssSize,uint64_t base,uint16_t etype,
                   const std::vector<OutSym>& symbols,uint64_t dataAlign,uint64_t bssAlign,
                   const std::vector<uint8_t>& rodata,uint64_t rodataAlign,
                   const std::vector<uint8_t>& debugLine,
                   const std::vector<uint8_t>& debugInfo,const std::vector<uint8_t>& debugAbbrev,
                   const std::vector<uint8_t>& ehFrame,
                   const std::vector<std::pair<uint64_t,uint64_t>>& ehFramePatches,
                   const std::vector<std::pair<uint64_t,uint64_t>>& ehFrameFdes,
                   // v0.23.51-dev: the thread-local block and its link-time
                   // virtual address. tlsVaddr is the base of the PT_TLS image;
                   // the .tdata section is placed at file offset (tlsVaddr-base)
                   // inside the data PT_LOAD so a single thread sees one copy.
                   // v0.23.52-dev: tbssSize is the zero-initialized tail of the
                   // block. It owns no file bytes — PT_TLS reports it as the
                   // part of p_memsz that lies past p_filesz, and the kernel
                   // zeroes it when it maps the PT_LOAD (there is no loader in
                   // a static image to do it).
                   const std::vector<uint8_t>& tls,uint64_t tlsVaddr,uint64_t tlsAlign,uint64_t tbssSize,
                   // v0.23.54-dev: page size for the loadable segments. 4096 is the
                   // historical (and default) value; 16384 is required so an app with
                   // targetSdk >= 35 loads on Android 15+ 16 KB-page devices (the
                   // dynamic linker rejects a LOAD segment whose p_align or vaddr/offset
                   // is not page-aligned). The ADRP relocation math stays 4 KB-granular
                   // (its immediate is scaled by 4096 in the encoding), and 16 KB is a
                   // superset of 4 KB, so no codegen changes. Default 4096 keeps every
                   // emitted byte identical to before.
                   uint64_t pageSize,
                   // Android terminal PIE (build-t --linux): a named
                   // interpreter makes this a dynamic PIE the bionic
                   // linker loads directly. PT_INTERP alone is not
                   // enough — bionic's prelink refuses an image with no
                   // PT_DYNAMIC / DT_GNU_HASH — so a minimal dynamic
                   // surface (null-only .dynsym, empty .dynstr, empty
                   // .gnu.hash, DT_FLAGS_1 PIE) rides in the header
                   // page padding. No DT_NEEDED unless pieImports
                   // names undefined functions for the loader to
                   // bind (动态库 dlopen imports): then .dynstr
                   // carries the DT_NEEDED + import names, .dynsym
                   // the undefined entries, .gnu.hash a chain
                   // covering them (loaders derive the dynsym count
                   // from it), and .rela.dyn an eager
                   // R_AARCH64_JUMP_SLOT per GOT slot.
                   // Address-valued .data fields travel as
                   // R_AARCH64_RELATIVE entries in .rela.dyn
                   // (pieRelocs), applied by the interpreter — or,
                   // for a static PIE (dynamicSurface, no interp),
                   // by the self-relocation entry stub linkObjects
                   // prepends, which parses this same PT_DYNAMIC.
                   const std::string& interp,
                   const std::vector<std::pair<uint64_t,uint64_t>>& pieRelocs,
                   bool dynamicSurface,
                   const std::vector<PieImport>& pieImports,
                   const std::vector<std::string>& pieNeeded){
    if(pageSize!=4096&&pageSize!=16384)throw Error("internal error: unsupported page size "+std::to_string(pageSize));
    const bool hasInterp=!interp.empty();
    const bool hasDynamic=dynamicSurface||hasInterp;
    const bool hasImports=!pieImports.empty();
    const bool hasRela=!pieRelocs.empty()||hasImports;
    if(hasImports&&!hasInterp)
        throw Error("internal error: PIE imports require an interpreter to bind them");
    // DT_NEEDED travels with undefined imports; a defined
    // thread-local descriptor (tls=2, this image's own TLS
    // block) binds against itself and needs no library.
    bool hasUndefinedImport=false;
    for(const auto& imp:pieImports)if(imp.tls!=2)hasUndefinedImport=true;
    if(pieNeeded.empty()==hasUndefinedImport)
        throw Error("internal error: PIE imports and DT_NEEDED must travel together");
    if(hasInterp&&(etype!=3||base!=0||interp[0]!='/'))
        throw Error("internal error: an interpreter requires an ET_DYN image at base 0 with an absolute interpreter path");
    if((hasDynamic||hasRela)&&(etype!=3||base!=0))
        throw Error("internal error: a dynamic PIE surface requires an ET_DYN image at base 0");
    const uint64_t off=pageSize;
    if(text.empty()||entryOffset>=text.size()||(entryOffset%4)!=0)throw Error("invalid entry offset for executable");
    if(base%pageSize)throw Error("internal error: executable base must be page aligned");
    const uint64_t textFileEnd=off+text.size();
    const bool hasRodataSection=!rodata.empty();
    const uint64_t rodataFileOff=hasRodataSection?alignUp(textFileEnd,pageSize):0;
    const uint64_t rodataVaddr=hasRodataSection?base+rodataFileOff:0;
    // v0.23.82-dev (§6.3 ELF-P2-4 / S-11): .rodata is placed on a page boundary,
    // but the section header declares the input's sh_addralign — up to 65536,
    // which parseObject accepts. When the declared alignment exceeds the page
    // size the placed address silently violates it, and no later layout step
    // re-checks it. The Dyn writer already refuses the same input; refuse it
    // here too instead of emitting a section header that lies about its own
    // alignment. The check is the invariant itself, so an alignment the page
    // placement already satisfies (anything up to the page size) still links.
    if(hasRodataSection&&rodataAlign>1&&rodataVaddr%rodataAlign)
        throw Error("cannot link: .rodata address is not aligned to its declared alignment "+std::to_string(rodataAlign)+" (page size "+std::to_string(pageSize)+")");
    const uint64_t afterRodata=hasRodataSection?rodataFileOff+rodata.size():textFileEnd;
    // v0.23.51-dev: the thread-local block rides in the data PT_LOAD, so the
    // segment exists even when there is no ordinary .data/.bss.
    // v0.23.52-dev: .tbss makes that true of a block with no initialized bytes
    // at all, so the test is "any thread-local storage", not "any .tdata bytes".
    const bool hasTdataSection=!tls.empty();
    const bool hasTbssSection=tbssSize>0;
    const bool hasTlsSection=hasTdataSection||hasTbssSection;
    const bool hasData=!data.empty()||bssSize>0||hasTlsSection;
    const bool hasDataSection=!data.empty();
    const bool hasBssSection=bssSize>0;
    // v0.23.76-dev: the data PT_LOAD must start at a boundary every section
    // inside it declares. Page alignment alone used to leave .data at
    // 0x403000 while its section header claimed 8192 from the input object.
    const uint64_t dataStartAlign=std::max(pageSize,std::max(dataAlign,std::max(bssAlign,tlsAlign)));
    uint64_t dataFileOff=0,dataVaddr=0;
    if(hasData){dataFileOff=alignUp(afterRodata,dataStartAlign);dataVaddr=base+dataFileOff;}
    // v0.23.51-dev: the PT_TLS image sits in the data PT_LOAD at file offset
    // (tlsVaddr-base), so the loader maps one copy per thread. The block goes
    // right after .data, not after .bss: a large zero-filled .bss between the
    // two would have to be written as padding to reach the block's file
    // offset, making the file grow with the .bss.
    uint64_t tlsFileOff=0;
    if(hasTlsSection){tlsFileOff=tlsVaddr-base; if(tlsFileOff<dataFileOff+data.size())throw Error("internal error: thread-local block must follow .data in the file");}
    // v0.23.52-dev: where the block ends, in file terms and in memory terms.
    // They differ precisely by .tbss: it starts at the block-aligned end of
    // .tdata and occupies address space only, so it moves memsz and not filesz.
    const uint64_t tlsFileEnd=hasTdataSection?tlsFileOff+tls.size():tlsFileOff;
    // v0.23.76-dev: .tbss declares tlsAlign too, so its start has to honour
    // that same value — a fixed 16 left a 32-aligned section half a block off.
    const uint64_t tbssFileOff=hasTbssSection?alignUp(tlsFileEnd,tlsAlign):tlsFileEnd;
    // tlsMemEnd is an offset in the same space as the file offsets and is also
    // the distance from `base` to the end of the thread-local block in memory.
    // Addresses add base; sizes subtract the segment's file offset.
    const uint64_t tlsMemEnd=hasTbssSection?tbssFileOff+tbssSize:tlsFileEnd;
    const uint64_t bssVaddr=hasTlsSection?base+alignUp(tlsMemEnd,bssAlign):dataVaddr+data.size();
    const uint64_t dataMemEnd=hasTlsSection?(bssSize>0?bssVaddr+bssSize:base+tlsMemEnd):dataVaddr+data.size()+bssSize;
    // v0.23.32-dev: .debug_info and .debug_abbrev, numbered after .debug_line.
    const bool hasDebugLine=!debugLine.empty();
    const bool hasDebugInfo=!debugInfo.empty();
    uint16_t next=2,idxRodata=0,idxData=0,idxBss=0,idxDebugLine=0,idxDebugAbbrev=0,idxDebugInfo=0;
    if(hasRodataSection)idxRodata=next++;
    if(hasDataSection)idxData=next++;
    if(hasBssSection)idxBss=next++;
    if(hasDebugLine)idxDebugLine=next++;
    if(hasDebugInfo){idxDebugAbbrev=next++;idxDebugInfo=next++;}
    // v0.23.33-dev: .eh_frame and its header, numbered after the debug sections.
    const bool hasEhFrame=!ehFrame.empty();
    uint16_t idxEhFrame=0,idxEhFrameHdr=0;
    if(hasEhFrame){idxEhFrame=next++;idxEhFrameHdr=next++;}
    uint16_t idxTdata=0;if(hasTdataSection)idxTdata=next++; // .tdata: the initialized part of the thread-local block
    uint16_t idxTbss=0;if(hasTbssSection)idxTbss=next++;    // v0.23.52-dev: .tbss, the zeroed tail (no file bytes)
    // Dynamic-PIE surface (interp only): .interp/.dynsym/.dynstr/
    // .gnu.hash/.dynamic, all in the header page (see below).
    uint16_t idxInterp=0,idxDynsym=0,idxDynstr=0,idxGnuHash=0,idxDynamic=0,idxRelaDyn=0;
    if(hasInterp)idxInterp=next++;
    if(hasDynamic){idxDynsym=next++;idxDynstr=next++;idxGnuHash=next++;idxDynamic=next++;}
    if(hasRela)idxRelaDyn=next++;
    const uint16_t idxText=1,idxSym=next++,idxStr=next++,idxShstr=next++,shnum=next;
    // v0.23.82-dev (§6.3 ELF-P2-3): the .tbss tail's offset inside the TLS
    // block, so a kind 5 symbol's st_value becomes its block offset. It is the
    // distance between the two section starts in the file, which is the same
    // distance in the block: the block is laid out contiguously in the data
    // PT_LOAD. With no .tdata the tail starts the block, so the offset is 0.
    const uint64_t tbssBlockOff=hasTbssSection?(tbssFileOff-tlsFileOff):0;
    const SymTable st=buildSymbolTable(symbols,base+off,dataVaddr,bssVaddr,idxText,idxData,idxBss,rodataVaddr,idxRodata,idxTdata,idxTbss,tbssBlockOff);
    const std::string shstr(std::string("\0.text",6)+(hasRodataSection?std::string("\0.rodata",8):std::string())
        +(hasDataSection?std::string("\0.data",6):std::string())+(hasBssSection?std::string("\0.bss",5):std::string())+(hasTdataSection?std::string("\0.tdata",7):std::string())+(hasTbssSection?std::string("\0.tbss",6):std::string())+std::string("\0.symtab",8)
        +std::string("\0.strtab",8)+std::string("\0.shstrtab",10)+(hasDebugLine?std::string("\0.debug_line",12):std::string())
        +(hasDebugInfo?std::string("\0.debug_abbrev",15)+std::string("\0.debug_info",13):std::string())
        +(hasEhFrame?std::string("\0.eh_frame",10)+std::string("\0.eh_frame_hdr",15):std::string())
        +(hasInterp?std::string("\0.interp",8):std::string())
        +(hasDynamic?std::string("\0.dynsym",8)+std::string("\0.dynstr",8)+std::string("\0.gnu.hash",10)+std::string("\0.dynamic",9):std::string())
        +(hasRela?std::string("\0.rela.dyn",10):std::string())+std::string("\0",1));
    auto nameAt=[&](const char* want)->uint32_t{size_t i=0;while(i<shstr.size()){std::string cur=shstr.c_str()+i;if(cur==want)return (uint32_t)i;i+=cur.size()+1;}throw Error("internal ELF layout error: missing section name");};
    // v0.23.51-dev: the thread-local block rides at the tail of the data
    // PT_LOAD, so the debug sections and symbol table must start after it, not
    // just after .data/.bss. tailStart is the highest occupied file offset.
    const uint64_t dataEnd=hasData?dataFileOff+data.size():(hasRodataSection?rodataFileOff+rodata.size():textFileEnd);
    // .tbss owns no file bytes, so it does not push tailStart out — the file
    // still ends where .tdata ends.
    const uint64_t tlsEnd=hasTdataSection?tlsFileOff+tls.size():0;
    const uint64_t tailStart=std::max(dataEnd,tlsEnd);
    const uint64_t debugLineOff=hasDebugLine?alignUp(tailStart,8):0;
    const uint64_t afterDebugLine=hasDebugLine?debugLineOff+debugLine.size():tailStart;
    const uint64_t debugAbbrevOff=hasDebugInfo?alignUp(afterDebugLine,8):0;
    const uint64_t debugInfoOff=hasDebugInfo?alignUp(debugAbbrevOff+debugAbbrev.size(),8):0;
    const uint64_t afterDebugInfo=hasDebugInfo?debugInfoOff+debugInfo.size():afterDebugLine;
    // Loaded tail: .bss/.tbss occupy address space past the last file
    // byte, so a later read-only PT_LOAD (.eh_frame/.rela.dyn) placed
    // from the file tail alone can start on the very page the
    // writable segment's memsz ends in; the loader maps it after the
    // RW segment and that page turns read-only, faulting writes to
    // tail globals (2026-12-25: HUI semantic probe, .rela.dyn at
    // 0x70000 over .bss ending 0x70028). Loaded sections therefore
    // start past the data segment's memory end, not its file end.
    const uint64_t loadedTail=hasData?std::max(afterDebugInfo,dataMemEnd-base):afterDebugInfo;
    // The unwind table has to be readable at run time, so it rides in a PT_LOAD
    // of its own — a PT_GNU_EH_FRAME that pointed outside every loadable
    // segment would be invisible to an unwinder that maps the image.
    const uint64_t ehFrameOff=hasEhFrame?alignUp(loadedTail,pageSize):0,ehFrameVaddr=hasEhFrame?base+ehFrameOff:0;
    const uint64_t ehFrameHdrOff=hasEhFrame?alignUp(ehFrameOff+ehFrame.size(),8):0,ehFrameHdrVaddr=hasEhFrame?base+ehFrameHdrOff:0;
    // An FDE says where its function is with a displacement from the field that
    // says it, so the table has to be at its final address before a single one
    // of them can be filled in. That is the whole reason the patches travel
    // with the bytes: only this function knows where the section lands.
    std::vector<uint8_t> ehFrameOut=ehFrame;
    for(const auto& p:ehFramePatches){
        if(p.first+4>ehFrameOut.size())throw Error("internal error: .eh_frame address patch is out of bounds");
        const int64_t disp=(int64_t)p.second-(int64_t)(ehFrameVaddr+p.first);
        if(disp<-2147483648ll||disp>2147483647ll)throw Error("internal error: .eh_frame displacement does not fit in 32 bits");
        for(int i=0;i<4;++i)ehFrameOut[(size_t)p.first+(size_t)i]=uint8_t((uint32_t)disp>>(8*i));
    }
    std::vector<uint8_t> ehFrameHdr;
    if(hasEhFrame){
        ehFrameHdr.push_back(1);                       // version
        ehFrameHdr.push_back(0x1b);                    // eh_frame_ptr: pcrel sdata4
        ehFrameHdr.push_back(0x03);                    // fde_count: udata4
        ehFrameHdr.push_back(0x3b);                    // table: datarel sdata4
        // Every displacement is from the field that holds it, or from the start
        // of this header for the table, which is what "datarel" means here.
        ehPut32(ehFrameHdr,(uint32_t)((int64_t)ehFrameVaddr-(int64_t)(ehFrameHdrVaddr+4)));
        ehPut32(ehFrameHdr,(uint32_t)ehFrameFdes.size());
        std::vector<std::pair<uint64_t,uint64_t>> sorted=ehFrameFdes;
        std::sort(sorted.begin(),sorted.end());
        for(const auto& e:sorted){
            ehPut32(ehFrameHdr,(uint32_t)((int64_t)e.first-(int64_t)ehFrameHdrVaddr));
            ehPut32(ehFrameHdr,(uint32_t)((int64_t)(ehFrameVaddr+e.second)-(int64_t)ehFrameHdrVaddr));
        }
    }
    const uint64_t ehFrameEnd=hasEhFrame?ehFrameHdrOff+ehFrameHdr.size():loadedTail;
    // .rela.dyn rides in its own read-only PT_LOAD past every other
    // loaded byte, so no existing address moves however many
    // RELATIVE relocations the program carries.
    const uint64_t relaDynOff=hasRela?alignUp(ehFrameEnd,pageSize):0;
    const uint64_t relaDynSize=uint64_t(pieRelocs.size()+pieImports.size())*24;
    const uint64_t relaDynEnd=hasRela?relaDynOff+relaDynSize:ehFrameEnd;
    const uint64_t symOff=alignUp((hasRela||hasEhFrame)?relaDynEnd:afterDebugInfo,8),symSize=uint64_t(st.syms.size())*sizeof(Sym);
    const uint64_t strOff=symOff+symSize,shstrOff=strOff+st.strtab.size();
    const uint64_t shoff=alignUp(shstrOff+shstr.size(),8);
    const uint16_t phnum=(uint16_t)(1+(hasRodataSection?1:0)+(hasData?1:0)+(hasTlsSection?1:0)+(hasEhFrame?2:0)+(hasDynamic?2:0)+(hasInterp?1:0)+(hasRela?1:0));
    // Header-page layout for the dynamic-PIE surface, right after the
    // program headers: interp string, .dynstr, .dynsym, .gnu.hash
    // (1 bucket, symoffset 1), .dynamic. Without imports that is the
    // historical minimal surface (1-byte .dynstr, null-only .dynsym,
    // empty .gnu.hash); with imports the strings, undefined symbols
    // and hash chain grow in the same header page. The first PT_LOAD
    // already covers the whole header page, so no segment boundary
    // or relocated address moves.
    std::string dynstr(1,'\0');
    std::vector<uint32_t> neededNameOff,importNameOff;
    for(const auto& lib:pieNeeded){neededNameOff.push_back(uint32_t(dynstr.size()));dynstr+=lib;dynstr.push_back('\0');}
    for(const auto& imp:pieImports){importNameOff.push_back(uint32_t(dynstr.size()));dynstr+=imp.name;dynstr.push_back('\0');}
    const uint64_t interpOff=sizeof(Ehdr)+uint64_t(phnum)*sizeof(Phdr);
    const uint64_t interpSize=hasInterp?interp.size()+1:0;
    const uint64_t dynstrOff=interpOff+interpSize;
    const uint64_t dynstrSize=dynstr.size();
    const uint64_t dynsymOff=alignUp(dynstrOff+dynstrSize,8);
    const uint64_t dynsymSize=uint64_t(1+pieImports.size())*24;
    const uint64_t gnuHashOff=dynsymOff+dynsymSize;             // 16 hdr + 8 bloom + 4 bucket + chain
    const uint64_t gnuHashSize=28+uint64_t(pieImports.size())*4;
    const uint64_t dynamicOff=alignUp(gnuHashOff+gnuHashSize,8);
    // Entries: GNU_HASH/STRTAB/SYMTAB/STRSZ/SYMENT/FLAGS_1 + DT_NULL,
    // one DT_NEEDED per library, DT_BIND_NOW+DT_FLAGS with imports,
    // DT_RELA/RELASZ/RELAENT with .rela.dyn, DT_RELACOUNT when
    // RELATIVE entries lead it.
    const uint64_t dynamicEntries=7+pieNeeded.size()+(hasImports?2:0)
        +(hasRela?3:0)+(!pieRelocs.empty()?1:0);
    const uint64_t dynamicSize=hasDynamic?dynamicEntries*16:0;
    if(hasDynamic&&dynamicOff+dynamicSize>off)
        throw Error("internal error: dynamic PIE surface does not fit the header page");
    Ehdr h{};initIdent(h,etype);h.entry=base+off+entryOffset;h.phoff=sizeof(Ehdr);h.phentsize=sizeof(Phdr);h.phnum=phnum;
    h.shoff=shoff;h.shentsize=sizeof(Shdr);h.shnum=shnum;h.shstrndx=idxShstr;
    Phdr p{};p.type=1;p.flags=5;p.offset=0;p.vaddr=base;p.paddr=base;p.filesz=textFileEnd;p.memsz=textFileEnd;p.align=pageSize;
    Phdr r{};if(hasRodataSection){r.type=1;r.flags=4;r.offset=rodataFileOff;r.vaddr=rodataVaddr;r.paddr=rodataVaddr;r.filesz=rodata.size();r.memsz=rodata.size();r.align=pageSize;}
    Phdr d{};if(hasData){d.type=1;d.flags=6;d.offset=dataFileOff;d.vaddr=dataVaddr;d.paddr=dataVaddr;
        // v0.23.51-dev: the thread-local block lives in this PT_LOAD, after
        // the .data bytes, so its file size reaches the end of .tdata.
        // v0.23.52-dev: .tbss is past that, and is the reason memsz now runs past
        // filesz — the kernel zeroes that tail when it maps the segment, which is
        // what makes a zero-initialized thread-local read as zero in a fresh
        // thread. A static image has no loader to do it. .bss follows the whole
        // TLS block, so it is part of memsz and not of filesz too.
        d.filesz=hasTlsSection?(tlsFileEnd-dataFileOff):data.size();
        d.memsz=dataMemEnd-dataVaddr;
        d.align=pageSize;}
    // v0.23.51-dev: the thread-local storage segment. One copy is mapped per
    // thread; main's entry stub points TPIDR_EL0 at its base (tlsVaddr).
    Phdr tl{};if(hasTlsSection){tl.type=7;tl.flags=6;tl.offset=tlsFileOff;tl.vaddr=tlsVaddr;tl.paddr=tlsVaddr;tl.filesz=tls.size();tl.memsz=tlsMemEnd-tlsFileOff;tl.align=tlsAlign;}
    // PT_LOAD covering both unwind sections, and PT_GNU_EH_FRAME naming the
    // header inside it — the pair an unwinder looks for.
    Phdr ef{};if(hasEhFrame){ef.type=1;ef.flags=4;ef.offset=ehFrameOff;ef.vaddr=ehFrameVaddr;ef.paddr=ehFrameVaddr;ef.filesz=ehFrameEnd-ehFrameOff;ef.memsz=ehFrameEnd-ehFrameOff;ef.align=pageSize;}
    Phdr efh{};if(hasEhFrame){efh.type=0x6474e550u;efh.flags=4;efh.offset=ehFrameHdrOff;efh.vaddr=ehFrameHdrVaddr;efh.paddr=ehFrameHdrVaddr;efh.filesz=ehFrameHdr.size();efh.memsz=ehFrameHdr.size();efh.align=4;}
    // Dynamic PIE: PT_PHDR (the linker finds the phdrs through it /
    // AT_PHDR), PT_INTERP naming the interpreter, PT_DYNAMIC for the
    // minimal dynamic surface. All read-only in the header page; the
    // linker writes nothing here (no DT_DEBUG, no relocations).
    Phdr ph{};if(hasDynamic){ph.type=6;ph.flags=4;ph.offset=sizeof(Ehdr);ph.vaddr=base+sizeof(Ehdr);ph.paddr=ph.vaddr;ph.filesz=uint64_t(phnum)*sizeof(Phdr);ph.memsz=ph.filesz;ph.align=8;}
    Phdr ip{};if(hasInterp){ip.type=3;ip.flags=4;ip.offset=interpOff;ip.vaddr=base+interpOff;ip.paddr=ip.vaddr;ip.filesz=interpSize;ip.memsz=interpSize;ip.align=1;}
    Phdr dy{};if(hasDynamic){dy.type=2;dy.flags=4;dy.offset=dynamicOff;dy.vaddr=base+dynamicOff;dy.paddr=dy.vaddr;dy.filesz=dynamicSize;dy.memsz=dynamicSize;dy.align=8;}
    Phdr rl{};if(hasRela){rl.type=1;rl.flags=4;rl.offset=relaDynOff;rl.vaddr=base+relaDynOff;rl.paddr=rl.vaddr;rl.filesz=relaDynSize;rl.memsz=relaDynSize;rl.align=pageSize;}
    std::vector<Shdr> sh(shnum);
    sh[idxText].name=nameAt(".text");sh[idxText].type=1;sh[idxText].flags=0x6;sh[idxText].addr=base+off;sh[idxText].offset=off;sh[idxText].size=text.size();sh[idxText].addralign=4;
    if(hasRodataSection){Shdr& e=sh[idxRodata];e.name=nameAt(".rodata");e.type=1;e.flags=0x2;e.addr=rodataVaddr;e.offset=rodataFileOff;e.size=rodata.size();e.addralign=rodataAlign;}
    if(hasDataSection){Shdr& e=sh[idxData];e.name=nameAt(".data");e.type=1;e.flags=0x3;e.addr=dataVaddr;e.offset=dataFileOff;e.size=data.size();e.addralign=dataAlign;}
    // v0.23.66-dev: a NOBITS section's sh_offset is the place its bytes would
    // have had, which is its address minus the segment's base — not the end of
    // whatever was written last. When a thread-local block is present the two
    // differ by .tbss (address space only) and by its alignment, and readelf
    // then printed a .bss whose offset disagreed with its address. GNU ld keeps
    // the pair in step: its .bss reads Off = Address - segment delta.
    if(hasBssSection){Shdr& e=sh[idxBss];e.name=nameAt(".bss");e.type=8;e.flags=0x3;e.addr=bssVaddr;e.offset=bssVaddr-base;e.size=bssSize;e.addralign=bssAlign;}
    if(hasTdataSection){Shdr& e=sh[idxTdata];e.name=nameAt(".tdata");e.type=1;e.flags=0x1|0x2|0x400;e.addr=tlsVaddr;e.offset=tlsFileOff;e.size=tls.size();e.addralign=tlsAlign;}
    if(hasTbssSection){Shdr& e=sh[idxTbss];e.name=nameAt(".tbss");e.type=8;e.flags=0x1|0x2|0x400;e.addr=base+tbssFileOff;e.offset=tbssFileOff;e.size=tbssSize;e.addralign=tlsAlign;}
    {Shdr& e=sh[idxSym];e.name=nameAt(".symtab");e.type=2;e.offset=symOff;e.size=symSize;e.link=idxStr;e.info=st.syms.size()>1?1u:0u;e.addralign=8;e.entsize=sizeof(Sym);}
    {Shdr& e=sh[idxStr];e.name=nameAt(".strtab");e.type=3;e.offset=strOff;e.size=st.strtab.size();e.addralign=1;}
    {Shdr& e=sh[idxShstr];e.name=nameAt(".shstrtab");e.type=3;e.offset=shstrOff;e.size=shstr.size();e.addralign=1;}
    if(hasDebugLine){Shdr& e=sh[idxDebugLine];e.name=nameAt(".debug_line");e.type=1;e.offset=debugLineOff;e.size=debugLine.size();e.addralign=1;}
    if(hasDebugInfo){
        {Shdr& e=sh[idxDebugAbbrev];e.name=nameAt(".debug_abbrev");e.type=1;e.offset=debugAbbrevOff;e.size=debugAbbrev.size();e.addralign=1;}
        {Shdr& e=sh[idxDebugInfo];e.name=nameAt(".debug_info");e.type=1;e.offset=debugInfoOff;e.size=debugInfo.size();e.addralign=1;}
    }
    if(hasEhFrame){
        {Shdr& e=sh[idxEhFrame];e.name=nameAt(".eh_frame");e.type=1;e.flags=0x2;e.addr=ehFrameVaddr;e.offset=ehFrameOff;e.size=ehFrame.size();e.addralign=4;}
        {Shdr& e=sh[idxEhFrameHdr];e.name=nameAt(".eh_frame_hdr");e.type=1;e.flags=0x2;e.addr=ehFrameHdrVaddr;e.offset=ehFrameHdrOff;e.size=ehFrameHdr.size();e.addralign=4;}
    }
    if(hasInterp){
        {Shdr& e=sh[idxInterp];e.name=nameAt(".interp");e.type=1;e.flags=0x2;e.addr=base+interpOff;e.offset=interpOff;e.size=interpSize;e.addralign=1;}
    }
    if(hasDynamic){
        {Shdr& e=sh[idxDynsym];e.name=nameAt(".dynsym");e.type=11;e.flags=0x2;e.addr=base+dynsymOff;e.offset=dynsymOff;e.size=dynsymSize;e.link=idxDynstr;e.info=1;e.addralign=8;e.entsize=24;}
        {Shdr& e=sh[idxDynstr];e.name=nameAt(".dynstr");e.type=3;e.flags=0x2;e.addr=base+dynstrOff;e.offset=dynstrOff;e.size=dynstrSize;e.addralign=1;}
        {Shdr& e=sh[idxGnuHash];e.name=nameAt(".gnu.hash");e.type=0x6ffffef6u;e.flags=0x2;e.addr=base+gnuHashOff;e.offset=gnuHashOff;e.size=gnuHashSize;e.link=idxDynsym;e.addralign=8;}
        {Shdr& e=sh[idxDynamic];e.name=nameAt(".dynamic");e.type=6;e.flags=0x2;e.addr=base+dynamicOff;e.offset=dynamicOff;e.size=dynamicSize;e.link=idxDynstr;e.addralign=8;e.entsize=16;}
    }
    if(hasRela){
        {Shdr& e=sh[idxRelaDyn];e.name=nameAt(".rela.dyn");e.type=4;e.flags=0x2;e.addr=base+relaDynOff;e.offset=relaDynOff;e.size=relaDynSize;e.addralign=8;e.entsize=24;if(hasImports)e.link=idxDynsym;}
    }
    std::ofstream o(path,std::ios::binary);if(!o)throw Error("cannot create output: "+path);
    // v0.23.81-dev: a failed earlier write leaves tellp() at -1, which cast
    // to uint64_t looks like a position past the target; report the write
    // failure instead of a bogus layout error.
    auto pad=[&](uint64_t target){if(!o)throw Error("failed writing output: "+path);auto pos=(uint64_t)o.tellp();if(pos>target)throw Error("internal ELF layout error");std::vector<char> z((size_t)(target-pos),0);if(!z.empty())o.write(z.data(),z.size());};
    o.write((char*)&h,sizeof h);
    if(hasDynamic)o.write((char*)&ph,sizeof ph);
    if(hasInterp)o.write((char*)&ip,sizeof ip);
    o.write((char*)&p,sizeof p);if(hasRodataSection)o.write((char*)&r,sizeof r);if(hasData)o.write((char*)&d,sizeof d);
    if(hasDynamic)o.write((char*)&dy,sizeof dy);
    if(hasTlsSection)o.write((char*)&tl,sizeof tl);
    if(hasEhFrame){o.write((char*)&ef,sizeof ef);o.write((char*)&efh,sizeof efh);}
    if(hasRela)o.write((char*)&rl,sizeof rl);
    if(hasDynamic){
        if(hasInterp){pad(interpOff);o.write(interp.c_str(),(std::streamsize)interpSize);}
        pad(dynstrOff);o.write(dynstr.data(),(std::streamsize)dynstr.size());
        pad(dynsymOff);
        {const char z[24]={};o.write(z,sizeof z);} // null symbol
        for(size_t i=0;i<pieImports.size();++i){
            // Undefined GLOBAL FUNC (0x12), or OBJECT (0x11) with
            // the declared size for an @外部变量 data import:
            // st_shndx=SHN_UNDEF, value 0. A thread-local is
            // STT_TLS (0x16): undefined for an import, defined
            // in .tdata/.tbss with st_value = block offset for
            // this image's own variable (the form the .so
            // writer emits and bionic's TLSDESC resolver
            // answers).
            const uint32_t nameOff=importNameOff[i];
            const uint8_t info=pieImports[i].tls?0x16:(pieImports[i].object?0x11:0x12),other=0;
            const uint16_t shndx=pieImports[i].tls==2
                ?(pieImports[i].tlsKind==5?(idxTbss?idxTbss:idxTdata):(idxTdata?idxTdata:idxTbss)):0;
            const uint64_t value=pieImports[i].tls==2?pieImports[i].tlsOffset:0;
            const uint64_t size=(pieImports[i].object||pieImports[i].tls)?pieImports[i].size:0;
            o.write((const char*)&nameOff,4);o.write((const char*)&info,1);
            o.write((const char*)&other,1);o.write((const char*)&shndx,2);
            o.write((const char*)&value,8);o.write((const char*)&size,8);
        }
        pad(gnuHashOff);
        { // .gnu.hash: nbuckets=1, symoffset=1, bloom_size=1,
          // bloom_shift=6. Without imports bloom=0, bucket=0 (the
          // historical empty table). With imports bucket[0]=1 and
          // the chain carries every import's hash, low bit set on
          // the last — loaders (glibc and bionic alike) derive the
          // .dynsym count by walking this chain, so a JUMP_SLOT
          // naming symbol 1..N is only in range if the chain
          // covers it. The bloom word gets both spec bits per hash.
            auto gnuHashName=[](const std::string& q)->uint32_t{
                uint32_t h=5381;for(unsigned char c:q)h=h*33u+c;return h;};
            const uint32_t hdr[4]={1,1,1,6};o.write((const char*)hdr,sizeof hdr);
            uint64_t bloom=0;
            for(const auto& imp:pieImports){
                const uint32_t h=gnuHashName(imp.name);
                bloom|=1ull<<(h%64);bloom|=1ull<<((h>>6)%64);
            }
            o.write((const char*)&bloom,sizeof bloom);
            const uint32_t bucket=hasImports?1u:0u;
            o.write((const char*)&bucket,sizeof bucket);
            for(size_t i=0;i<pieImports.size();++i){
                uint32_t h=gnuHashName(pieImports[i].name)&~1u;
                if(i+1==pieImports.size())h|=1u;
                o.write((const char*)&h,sizeof h);
            }
        }
        pad(dynamicOff);
        { // .dynamic: hash/symtab surface + PIE flag; DT_NEEDED +
          // eager binding with imports; DT_RELA* when relocations
          // travel along (RELATIVE first, DT_RELACOUNT counts them).
            std::vector<std::pair<int64_t,uint64_t>> dyn={
                {0x6ffffef5ll,base+gnuHashOff},{5,base+dynstrOff},{6,base+dynsymOff},
                {10,dynstrSize},{11,24},{0x6ffffffbll,0x08000000ull}};
            for(uint32_t nameOff:neededNameOff)dyn.push_back({1,nameOff}); // DT_NEEDED
            if(hasImports){
                dyn.push_back({24,0});   // DT_BIND_NOW
                dyn.push_back({30,8});   // DT_FLAGS: DF_BIND_NOW
            }
            if(hasRela){
                dyn.push_back({7,base+relaDynOff});
                dyn.push_back({8,relaDynSize});
                dyn.push_back({9,24});
                if(!pieRelocs.empty())
                    dyn.push_back({0x6ffffff9ll,uint64_t(pieRelocs.size())}); // DT_RELACOUNT
            }
            dyn.push_back({0,0});
            if(dyn.size()*16!=dynamicSize)
                throw Error("internal error: dynamic entry count mismatch");
            for(const auto& e:dyn){o.write((const char*)&e.first,8);o.write((const char*)&e.second,8);}
        }
    }
    pad(off);
    o.write((const char*)text.data(),text.size());
    if(hasRodataSection){pad(rodataFileOff);o.write((const char*)rodata.data(),rodata.size());}
    if(hasData){pad(dataFileOff);if(!data.empty())o.write((const char*)data.data(),data.size());}
    if(hasTdataSection){pad(tlsFileOff);o.write((const char*)tls.data(),tls.size());}
    if(hasDebugLine){pad(debugLineOff);o.write((const char*)debugLine.data(),debugLine.size());}
    if(hasDebugInfo){pad(debugAbbrevOff);o.write((const char*)debugAbbrev.data(),debugAbbrev.size());
        pad(debugInfoOff);o.write((const char*)debugInfo.data(),debugInfo.size());}
    if(hasEhFrame){pad(ehFrameOff);o.write((const char*)ehFrameOut.data(),ehFrameOut.size());
        pad(ehFrameHdrOff);o.write((const char*)ehFrameHdr.data(),ehFrameHdr.size());}
    if(hasRela){
        pad(relaDynOff);
        for(const auto& r:pieRelocs){
            const uint64_t info=1027; // R_AARCH64_RELATIVE, symbol 0
            o.write((const char*)&r.first,8);
            o.write((const char*)&info,8);
            o.write((const char*)&r.second,8); // addend = target vaddr
        }
        for(size_t i=0;i<pieImports.size();++i){
            // R_AARCH64_JUMP_SLOT (1026) for a function import's
            // GOT slot, R_AARCH64_GLOB_DAT (1025) for an
            // @外部变量 data import's GOT slot, or
            // R_AARCH64_TLSDESC (1031) for a thread-local's
            // descriptor pair, naming its .dynsym entry (index
            // i+1, after the null symbol). Eager binding fills
            // all three before entry.
            const uint64_t info=(uint64_t(i+1)<<32)|(pieImports[i].tls?1031:(pieImports[i].object?1025:1026));
            const int64_t addend=0;
            o.write((const char*)&pieImports[i].gotVaddr,8);
            o.write((const char*)&info,8);
            o.write((const char*)&addend,8);
        }
    }
    pad(symOff);o.write((const char*)st.syms.data(),(std::streamsize)symSize);
    o.write(st.strtab.data(),(std::streamsize)st.strtab.size());o.write(shstr.data(),(std::streamsize)shstr.size());
    pad(shoff);o.write((const char*)sh.data(),(std::streamsize)(shnum*sizeof(Shdr)));
    if(!o)throw Error("failed writing ELF executable");
    o.close();
    if(!o)throw Error("failed closing ELF executable: "+path);
    if(::chmod(path.c_str(),0755)!=0)throw Error("cannot mark ELF executable as executable: "+path+": "+std::strerror(errno));
}
#pragma pack(push,1)
struct Rela { uint64_t offset,info; int64_t addend; };
#pragma pack(pop)
// Conservative "does this expression produce a ptr?" test used for global
// runtime initializers: globals are i32/i32[] storage, so a pointer-typed
// initializer would silently keep only the low 32 bits of an address.
bool exprYieldsPtr(const Expr& e,const FlatStrMap<char>& ptrReturnFns,const FlatStrMap<char>& arrayNames){
    switch(e.k){
        case Expr::String:return true;
        case Expr::Embed:return true;
        case Expr::Deref:return true;
        case Expr::Var:return arrayNames.count(e.name)!=0;
        case Expr::Call:return ptrReturnFns.count(e.name)!=0;
        case Expr::Add:case Expr::Sub:return exprYieldsPtr(*e.a,ptrReturnFns,arrayNames)||exprYieldsPtr(*e.b,ptrReturnFns,arrayNames);
        case Expr::SizeOf: case Expr::Len: return false;   // v0.23.35-dev: a folded i32 constant
        default:return false;
    }
}
ObjectLayout layoutObject(const std::vector<CompiledFunction>& funcs,const std::vector<Global>& globals,bool frameInfo){
    ObjectLayout L;
    // v0.23.52-dev: does this thread-local global carry any non-zero byte?
    // `rawData` is the folded initializer of an array or a struct — it is what
    // says `tls let a : [i32;3] = [1,2,3];` is initialized. Until this release
    // only the scalar `init`/`wideInit` was consulted, so an initialized array
    // was silently treated as all zeroes and landed in .bss-with-a-TPIDR_EL0
    // address: the bytes the program wrote were lost.
    auto tlsHasInit=[](const Global& g)->bool{
        if(!g.rawData.empty())return true;
        // An f64 initializer's bits live in wideInit, like an i64's;
        // tyIs64 alone missed it and the variable landed in .tbss
        // with its initializer silently dropped (P5 GD check).
        return (tyIs64(g.ty)||g.ty==Ty::F64)?g.wideInit!=0:g.init!=0;
    };
    // Collected in source order, then placed .tdata-first — see the comment at
    // the `if (g.tls)` branch below for why the placement is not in source order.
    std::vector<const Global*> tlsInit,tlsZero;
    // Reserves (2026-12-16): the template program TU lays out 14k
    // functions / 34k globals; growing ins/globals/data/rodata by
    // doubling copied the multi-MB text several times per build.
    // Sizes are exact for ins/globals and a rawData sum for the
    // byte sections (scalar slots add a little more, amortised).
    {
        size_t totalIns=0,totalRows=0;
        for(const auto& f:funcs){totalIns+=f.code.size();totalRows+=f.lineRows.size();}
        L.ins.reserve(totalIns);
        if(totalRows)L.lineRows.reserve(totalRows);
        L.functions.reserve(funcs.size()*2+1);
        if(frameInfo){
            L.frameBytes.reserve(funcs.size()*2+1);
            L.frameWords.reserve(funcs.size()*2+1);
        }
        L.globals.reserve(globals.size());
        size_t dataBytes=0,rodataBytes=0;
        for(const auto& g:globals){
            if(g.external)continue;
            if(g.readOnlyData||g.isString)rodataBytes+=g.rawData.size();
            else if(!g.tls)dataBytes+=g.rawData.size();
        }
        if(dataBytes)L.data.reserve(dataBytes);
        if(rodataBytes)L.rodata.reserve(rodataBytes);
    }
    for(const auto& f:funcs){uint64_t off=L.ins.size()*4;L.functions[f.name]={off,uint64_t(f.code.size())*4};
        if(frameInfo){
            L.frameBytes[f.name]=f.frameBytes;   // v0.23.77-dev
            L.frameWords[f.name]=f.frameWords;   // v0.23.77-dev
        }
        // A row whose instruction index is past the end of the function would
        // point into the next one, so it is dropped rather than mis-attributed.
        for(const auto& r:f.lineRows)if(r.ins<f.code.size())L.lineRows.push_back({off+uint64_t(r.ins)*4u,r.line});
        L.ins.insert(L.ins.end(),f.code.begin(),f.code.end());}
    for(const auto& g:globals){
        if(g.external)continue;
        // v0.23.51-dev: a thread-local global goes into the per-thread block
        // (kind 4), not .data/.bss. It is laid out exactly like a scalar slot —
        // its initializer bytes copied in when non-zero — and later reached by
        // `TPIDR_EL0 + offset` (local-exec), so the linker's 4-byte slot and
        // 4-byte alignment invariants still hold.
        // v0.23.52-dev: a thread-local global is collected rather than laid out
        // here. Its block offset is no longer its source position: .tdata holds
        // the initialized ones and .tbss the zero-initialized ones, .tbss starts
        // where .tdata ends, and the two are placed in that order — which is
        // what GNU ld does (`__thread int a = 7; __thread int b;` gives a at 0 in
        // .tdata and b at 8 in .tbss, checked on this machine). Laying them out
        // in source order would interleave the two sections and make a single
        // pair of contiguous .tdata/.tbss sections impossible.
        if(g.tls){
            if(!g.dataRelocs.empty())
                throw Error("a thread-local global cannot carry address-valued fields: "+g.name);
            (tlsHasInit(g)?tlsInit:tlsZero).push_back(&g); continue; }
        // A global is aligned to at least its own storage width: an i64 sits on
        // an 8-byte boundary. For i32/bool/u8/u16 the width is <= the previous
        // floor of 4, so every pre-existing layout is unchanged.
        // v0.23.71-dev: an @embed blob may ask for a boundary; an ordinary
        // string literal still packs at byte granularity (a=1), so nothing
        // pre-existing moves. The section's declared alignment is the maximum
        // of all requests, and the zero padding that reaches it is emitted
        // into .rodata itself.
        // A non-array struct global's folded image is the
        // authoritative size: bootstrap-TU struct globals
        // (the carrier nr address table) carry a sid from
        // the bootstrap parser's type tables, which no longer
        // index g_structs by layout time, so tySize would
        // read an unrelated lowering struct. For a lowering
        // struct global rawData.size() == tySize, unchanged.
        const bool structImage=tyIsStruct(g.ty)&&!g.isArray&&
                               !g.rawData.empty();
        const uint64_t a=g.isString?(g.fromEmbed?g.align:1)
            :structImage?std::max<uint64_t>(g.align<4?4:g.align,8)
            :std::max<uint64_t>(g.align<4?4:g.align,tySize(g.ty));
        if(g.readOnlyData){
            if(g.isArray && g.rawData.size()!=uint64_t(g.count)*tySize(g.ty))
                throw Error("internal compiler error: read-only array initializer size mismatch: "+g.name);
            if(a>L.rodataAlign)L.rodataAlign=a;
            L.rodata.resize((size_t)alignUp(L.rodata.size(),a),0);
            const uint64_t off=L.rodata.size();
            L.globals.push_back({g.name,3,off,g.rawData.size()});
            L.rodata.insert(L.rodata.end(),g.rawData.begin(),g.rawData.end());
            continue;
        }
        if(g.isString){if(a>L.rodataAlign)L.rodataAlign=a;L.rodata.resize((size_t)alignUp(L.rodata.size(),a),0);uint64_t off=L.rodata.size();L.globals.push_back({g.name,3,off,g.rawData.size()});L.rodata.insert(L.rodata.end(),g.rawData.begin(),g.rawData.end());continue;}
        const uint64_t esz=structImage?g.rawData.size()
                                       :tySize(g.ty);  // bytes per element
        const uint64_t sz=g.isArray?uint64_t(g.count)*esz:esz;
        // Every global object is laid out as a 4-byte-sized slot so the object
        // linker's `s.size%4==0` and `s.value%4==0` invariants hold. i32/i64
        // slots are already multiples of 4, so only u8/u16 (and their arrays)
        // gain trailing zero padding; the meaningful esz bytes stay at the slot
        // start and the narrow load/store forms address them directly.
        const uint64_t slot=alignUp(sz,4);
        // A struct global carries the bytes its constant initializer was
        // folded into; nothing else about it differs — it is one aligned
        // object, in .data when the bytes are not all zero and in .bss when
        // they are. v0.23.28-dev: `let pts : Point [ 4 ] = Point { … }` is
        // the same object N times over, so the aggregate's bytes are repeated
        // once per element — the in-memory image of "every element is a copy".
        if(tyIsStruct(g.ty)){
            const uint64_t n=g.isArray?g.count:1;
            if(g.init==0){L.bssSize=alignUp(L.bssSize,a);L.globals.push_back({g.name,2,L.bssSize,slot});L.bssSize+=slot;continue;}
            L.data.resize((size_t)alignUp(L.data.size(),a),0);
            const uint64_t off=L.data.size();
            L.globals.push_back({g.name,1,off,slot});
            for(const auto& r:g.dataRelocs){
                if(r.offset>slot||slot-r.offset<8)
                    throw Error("internal compiler error: data relocation out of bounds: "+g.name);
                L.dataRelocs.push_back({off+r.offset,r.symbol,r.addend});
            }
            if(g.isArray && g.rawData.size()==sz)
                L.data.insert(L.data.end(),g.rawData.begin(),g.rawData.end());
            else
                for(uint64_t i=0;i<n;++i)
                    L.data.insert(L.data.end(),g.rawData.begin(),g.rawData.end());
            L.data.resize((size_t)(off+slot),0);
            continue;
        }
        if(g.isArray&&!g.rawData.empty()){
            if(g.rawData.size()!=sz)throw Error("internal compiler error: global array initializer size mismatch: "+g.name);
            bool allZero=true;for(const uint8_t b:g.rawData)if(b){allZero=false;break;}
            if(allZero){L.bssSize=alignUp(L.bssSize,a);L.globals.push_back({g.name,2,L.bssSize,slot});L.bssSize+=slot;continue;}
            L.data.resize((size_t)alignUp(L.data.size(),a),0);const uint64_t off=L.data.size();
            L.globals.push_back({g.name,1,off,slot});
            L.data.insert(L.data.end(),g.rawData.begin(),g.rawData.end());
            L.data.resize((size_t)(off+slot),0);
            continue;
        }
        const bool wide64=tyIs64(g.ty)||g.ty==Ty::F64;
        if(wide64?g.wideInit==0:g.init==0){L.bssSize=alignUp(L.bssSize,a);L.globals.push_back({g.name,2,L.bssSize,slot});L.bssSize+=slot;}
        else{L.data.resize((size_t)alignUp(L.data.size(),a),0);uint64_t off=L.data.size();L.globals.push_back({g.name,1,off,slot});
            const uint64_t v=wide64?g.wideInit:(uint64_t)(uint32_t)g.init;
            const uint64_t n=g.isArray?g.count:1;
            for(uint64_t i=0;i<n;++i)for(uint64_t b=0;b<esz;++b)L.data.push_back(uint8_t(v>>(8*b)));
            L.data.resize((size_t)(off+slot),0);}
    }
    // ---- v0.23.52-dev: place the thread-local block ------------------------
    if(!tlsInit.empty()||!tlsZero.empty()){
        // v0.23.79-dev (D-05): the block's declared alignment is the widest
        // @align among its members. .tbss must start on that boundary too, so
        // the writer's alignUp(..., tlsAlign) lands exactly on tbssBase.
        for(const Global* g:tlsInit)L.tlsAlign=std::max(L.tlsAlign,std::max<uint64_t>(g->align,4));
        for(const Global* g:tlsZero)L.tlsAlign=std::max(L.tlsAlign,std::max<uint64_t>(g->align,4));
        // The same 4-byte slot rule the ordinary globals follow: every object is
        // a multiple of 4 bytes so the object linker's invariants hold, and the
        // offset recorded is the block offset — which is what both access models
        // need (local-exec adds it to TPIDR_EL0 directly; global-dynamic
        // carries it in the descriptor's DTPOFF64 addend).
        auto place=[&](const Global& g,int kind,uint64_t& cur){
            const uint64_t a=std::max<uint64_t>(g.align<4?4:g.align,tySize(g.ty));
            const uint64_t esz=tySize(g.ty);
            const uint64_t sz=g.isArray?uint64_t(g.count)*esz:esz;
            const uint64_t slot=alignUp(sz,4);
            const uint64_t off=alignUp(cur,a);
            if(kind==4){
                L.tls.resize((size_t)(off+slot),0);
                if(!g.rawData.empty()){
                    // An array or struct initializer: its folded bytes, repeated
                    // once per element exactly as .data does it.
                    const uint64_t n=g.isArray?g.count:1;
                    for(uint64_t i=0;i<n;++i){
                        const uint64_t at=off+i*g.rawData.size();
                        if(at+g.rawData.size()>off+slot)break;
                        for(size_t b=0;b<g.rawData.size();++b)L.tls[(size_t)at+b]=g.rawData[b];
                    }
                } else {
                    const uint64_t v=(tyIs64(g.ty)||g.ty==Ty::F64)?g.wideInit:(uint64_t)(uint32_t)g.init;
                    const uint64_t n=g.isArray?g.count:1;
                    for(uint64_t i=0;i<n;++i)for(uint64_t b=0;b<esz;++b)L.tls[(size_t)(off+i*esz+b)]=uint8_t(v>>(8*b));
                }
            }
            cur=off+slot;
            L.globals.push_back({g.name,kind,off,slot});
        };
        uint64_t cur=0;
        for(const Global* g:tlsInit)place(*g,4,cur);
        L.tlsSize=cur;
        // .tbss begins at the first block-aligned offset past .tdata. The gap is
        // part of the block — PT_TLS's memsz covers it — but it holds no bytes.
        cur=alignUp(cur,L.tlsAlign);
        const uint64_t tbssBase=cur;
        L.tbssBase=tbssBase;
        for(const Global* g:tlsZero)place(*g,5,cur);
        L.tbssSize=cur-tbssBase;
        L.tls.resize((size_t)L.tlsSize,0);
    }
    return L;
}
// ===========================================================================
// .debug_line (v0.23.12-dev, P4.2)
//
// A DWARF v4 line-number program: one unit per input object, one row per
// statement boundary. This is what a debugger reads to answer "which source
// line is this instruction?" and "where does a breakpoint for line N go?" —
// so that `lldb a.out` followed by `b foo.ast:12` lands on the right
// instruction, and a backtrace shows source lines instead of addresses.
//
// Addresses are written as offsets from the start of the unit's own .text,
// because a relocatable object cannot know where its text will land. Every
// address field is therefore a patch site (DebugLineBlob::patchSites), carried
// in .rela.debug_line as an R_AARCH64_ABS64 against the .text section symbol;
// the linker adds the final text virtual address.
// ===========================================================================
static void dbgPut16(std::vector<uint8_t>& o,uint16_t v){o.push_back(uint8_t(v&0xffu));o.push_back(uint8_t(v>>8));}
static void dbgPut32(std::vector<uint8_t>& o,uint32_t v){for(int i=0;i<4;++i)o.push_back(uint8_t(v>>(8*i)));}
static void dbgPut64(std::vector<uint8_t>& o,uint64_t v){for(int i=0;i<8;++i)o.push_back(uint8_t(v>>(8*i)));}
static void dbgUleb(std::vector<uint8_t>& o,uint64_t v){do{uint8_t b=uint8_t(v&0x7fu);v>>=7;if(v)b|=0x80u;o.push_back(b);}while(v);}
static void dbgSleb(std::vector<uint8_t>& o,int64_t v){
    for(;;){uint8_t b=uint8_t(v&0x7fu);v>>=7;
        if((v==0&&!(b&0x40u))||(v==-1&&(b&0x40u))){o.push_back(b);break;}
        o.push_back(uint8_t(b|0x80u));}
}
// R_AARCH64_ABS64: the only relocation .debug_line needs. Every address in the
// line program is one 64-bit field, so a plain absolute write is enough.
static constexpr uint32_t kRelAbs64=257;
// v0.23.51-dev: R_AARCH64_TLSLE_ADD_TPREL_LO12-style fill for thread-local
// v0.23.33-dev: R_AARCH64_PREL32, for an .eh_frame FDE's initial_location in a
// relocatable object — the field is a 32-bit PC-relative displacement, which
// is exactly what "S + A - P" writes.
static constexpr uint32_t kRelPrel32=261;
void dbgPatchAddress(std::vector<uint8_t>& bytes,uint64_t site,uint64_t value){
    if(site>bytes.size()||bytes.size()-site<8)throw Error("internal error: .debug_line address patch site is out of bounds");
    for(int i=0;i<8;++i)bytes[(size_t)site+(size_t)i]=uint8_t(value>>(8*i));
}
// Rows are (text offset, 1-based source line), ascending in address.
DebugLineBlob encodeDebugLine(const std::vector<std::pair<uint64_t,uint32_t>>& rowsIn,
                                     uint64_t textSize,
                                     const std::string& compDir,
                                     const std::string& fileName){
    DebugLineBlob out;
    // Drop rows outside .text and collapse repeats: two rows at one address are
    // ambiguous to a debugger, and the earlier one is the one that owns it.
    std::vector<std::pair<uint64_t,uint32_t>> rows;
    for(const auto& r:rowsIn){
        if(r.second==0||r.first>=textSize)continue;
        if(!rows.empty()&&rows.back().first==r.first)continue;
        rows.push_back(r);
    }
    if(rows.empty())return out;
    std::vector<uint8_t> prog;
    auto advancePc=[&](uint64_t delta){ if(delta==0)return; prog.push_back(0x02);dbgUleb(prog,delta/4); };
    prog.push_back(0x00);dbgUleb(prog,9);prog.push_back(0x02);   // DW_LNE_set_address
    const uint64_t addrSite=prog.size();
    dbgPut64(prog,0);
    uint64_t addr=0;int64_t line=1;
    for(const auto& r:rows){
        advancePc(r.first-addr);addr=r.first;
        if(r.second!=(uint32_t)line){prog.push_back(0x03);dbgSleb(prog,(int64_t)r.second-line);line=r.second;}
        prog.push_back(0x01);                                    // DW_LNS_copy
    }
    advancePc(textSize-addr);
    prog.push_back(0x00);dbgUleb(prog,1);prog.push_back(0x01);   // DW_LNE_end_sequence
    std::vector<uint8_t> h;
    dbgPut32(h,0);              // unit_length (patched below)
    dbgPut16(h,4);              // DWARF version 4
    dbgPut32(h,0);              // header_length (patched below)
    h.push_back(4);             // minimum_instruction_length: 4 bytes per instruction
    h.push_back(1);             // maximum_operations_per_instruction (v4 only)
    h.push_back(1);             // default_is_stmt
    h.push_back(uint8_t(0xfb)); // line_base = -5
    h.push_back(14);            // line_range
    h.push_back(13);            // opcode_base
    static const uint8_t kStdLens[12]={0,1,1,1,1,0,0,0,1,0,0,1};
    for(uint8_t b:kStdLens)h.push_back(b);
    // A DWARF v4 line table normally leaves the directory to DW_AT_comp_dir in
    // .debug_info, and Aster emits no .debug_info. So the directory goes in the
    // include_directories list and the file points at it (indices there are
    // 1-based), which makes the full source path discoverable on its own.
    const std::string dir=compDir.empty()?std::string("."):compDir;
    h.insert(h.end(),dir.begin(),dir.end());h.push_back(0);h.push_back(0);  // include_directories + terminator
    const std::string file=fileName.empty()?std::string("<aster>"):fileName;
    h.insert(h.end(),file.begin(),file.end());h.push_back(0);
    dbgUleb(h,1);dbgUleb(h,0);dbgUleb(h,0);                                  // dir index, mtime, length
    h.push_back(0);                                                          // file_names terminator
    const uint32_t headerLength=uint32_t(h.size()-10),unitLength=uint32_t(h.size()-4+prog.size());
    for(int i=0;i<4;++i)h[(size_t)i]=uint8_t(unitLength>>(8*i));
    for(int i=0;i<4;++i)h[(size_t)(6+i)]=uint8_t(headerLength>>(8*i));
    out.bytes=h;out.bytes.insert(out.bytes.end(),prog.begin(),prog.end());
    out.patchSites.push_back(uint64_t(h.size())+addrSite);
    return out;
}
// ===========================================================================
// v0.23.32-dev: a DWARF v4 .debug_info section. The line table answers "which
// source line is this instruction?"; this answers the three questions a line
// table cannot: what is this thing *called*, what *type* is it, and *where*
// does it live. Without it a debugger can show a backtrace with file and line
// and still print nothing for `p x` — there is no name, no type and no address
// for any variable anywhere in the image, because a line program is addresses
// and lines and nothing else.
//
// The shape is one compilation unit per input object, exactly as the line
// table does it, so a link of two -g objects carries two units. Addresses are
// written as zero and carried in .rela.debug_info as R_AARCH64_ABS64 against
// the symbol they name — a function symbol for a subprogram's low_pc, a global
// symbol for DW_OP_addr, the .text section symbol for the unit's own range —
// and the linker fills them in. That is the same patch-site mechanism the line
// program already uses, and it is why an object can be linked anywhere.
//
// One .debug_abbrev serves every unit: the table below is a fixed declaration
// of every DIE shape this compiler can emit, so two objects' abbreviation
// tables are byte-identical and a link keeps one copy at offset 0.
// ===========================================================================
// Abbreviation codes. The table is part of the format an object ships, so the
// codes are fixed rather than allocated per unit.
enum : uint8_t {
    kAbbrCu=1,kAbbrBaseType=2,kAbbrPointer=3,kAbbrArray=4,kAbbrSubrange=5,
    kAbbrStruct=6,kAbbrMember=7,kAbbrSubprogram=8,kAbbrGlobalVar=9,
    kAbbrLocalVar=10,kAbbrParam=11,kAbbrUnspecified=12,
    // v0.23.51-dev: a function's type is a DW_TAG_subroutine_type that names its
    // return type and parameter types — not the bare return type — so a debugger
    // reads `p foo` as the whole signature, and DW_AT_decl_file names the source
    // file (index 1, the one entry the line table emits).
    kAbbrSubroutineType=13,kAbbrFormalParam=14,
    // v0.23.70-dev: a union is DW_TAG_union_type, not a structure_type.
    kAbbrUnion=15
};
// DWARF v4, 64-bit addresses: unit_length, version, debug_abbrev_offset,
// address_size. A DW_FORM_ref4 is an offset from the byte after this header,
// which is why the writer's own offsets need no adjusting.
static constexpr uint64_t kCuHeaderSize=11;
static const std::vector<uint8_t>& debugAbbrevTable(){
    static const std::vector<uint8_t> t=[]{
        struct A{uint8_t code;uint32_t tag;uint8_t kids;std::vector<std::pair<uint16_t,uint16_t>> at;};
        // Attributes
        const uint16_t kName=0x03,kLoc=0x02,kStmt=0x10,kLowPc=0x11,kHighPc=0x12,kLang=0x13,
            kCompDir=0x1b,kProducer=0x25,kByteSize=0x0b,kEncoding=0x3e,kType=0x49,
            kUpper=0x2f,kMemberLoc=0x38,kDeclLine=0x3b,kExternal=0x3f,kFrameBase=0x40,
            kDeclFile=0x3a;
        // Forms
        // v0.23.77-dev (audit A-09): DW_AT_stmt_list is a section offset, and
        // in a DWARF4 unit (the version this writer emits) that is
        // DW_FORM_sec_offset (0x17) — not DW_FORM_data4. LLVM's verifier
        // rejects the data4 spelling outright ("DIE has invalid
        // DW_AT_stmt_list encoding"), which is what lldb reports before it
        // will read the line table. The value is still the 4-byte offset a
        // 32-bit DWARF section uses; only the form changes.
        const uint16_t fAddr=0x01,fData1=0x0b,fData2=0x05,fData4=0x06,fData8=0x07,
            fStr=0x08,fRef4=0x13,fExpr=0x18,fFlagPresent=0x19,fSecOffset=0x17;
        const A defs[]={
            {kAbbrCu,0x11,1,{{kProducer,fStr},{kLang,fData2},{kName,fStr},{kCompDir,fStr},
                             {kLowPc,fAddr},{kHighPc,fData8},{kStmt,fSecOffset}}},
            {kAbbrBaseType,0x24,0,{{kName,fStr},{kByteSize,fData1},{kEncoding,fData1}}},
            {kAbbrPointer,0x0f,0,{{kByteSize,fData1},{kType,fRef4}}},
            {kAbbrArray,0x01,1,{{kType,fRef4}}},
            {kAbbrSubrange,0x21,0,{{kUpper,fData4}}},
            {kAbbrStruct,0x13,1,{{kName,fStr},{kByteSize,fData2}}},
            // v0.23.70-dev: DW_TAG_union_type — same attributes, different tag.
            // Always present: the linker keeps only the first .debug_abbrev, so
            // a conditional entry would silently corrupt other objects.
            {kAbbrUnion,0x17,1,{{kName,fStr},{kByteSize,fData2}}},
            {kAbbrMember,0x0d,0,{{kName,fStr},{kType,fRef4},{kMemberLoc,fData4}}},
            {kAbbrSubprogram,0x2e,1,{{kName,fStr},{kLowPc,fAddr},{kHighPc,fData8},{kFrameBase,fExpr},
                                     {kType,fRef4},{kDeclFile,fData1},{kDeclLine,fData4},{kExternal,fFlagPresent}}},
            // v0.23.51-dev: DW_TAG_subroutine_type — the type a subprogram's
            // DW_AT_type points at. It names the return type and carries one
            // DW_TAG_formal_parameter child per parameter; a function with no
            // parameters is simply a subroutine_type with no children.
            {kAbbrSubroutineType,0x15,1,{{kType,fRef4}}},
            {kAbbrFormalParam,0x05,0,{{kName,fStr},{kType,fRef4}}},
            {kAbbrGlobalVar,0x34,0,{{kName,fStr},{kType,fRef4},{kLoc,fExpr},{kExternal,fFlagPresent}}},
            {kAbbrLocalVar,0x34,0,{{kName,fStr},{kType,fRef4},{kLoc,fExpr},{kDeclLine,fData4}}},
            {kAbbrParam,0x05,0,{{kName,fStr},{kType,fRef4},{kLoc,fExpr},{kDeclLine,fData4}}},
            // DW_TAG_unspecified_type: the target of an untyped ptr.
            {kAbbrUnspecified,0x3b,0,{}}
        };
        std::vector<uint8_t> o;
        for(const A& d:defs){
            dbgUleb(o,d.code);dbgUleb(o,d.tag);o.push_back(d.kids);
            for(const auto& p:d.at){dbgUleb(o,p.first);dbgUleb(o,p.second);}
            o.push_back(0);o.push_back(0);
        }
        o.push_back(0);   // end of the table
        return o;
    }();
    return t;
}
struct DwarfDieWriter {
    std::vector<uint8_t> info;                 // the DIE bytes, header excluded
    std::vector<DebugInfoBlob::Patch> patches; // offsets are relative to `info`
    std::map<std::string,uint32_t> types;      // type key -> DIE offset
    // A DW_FORM_ref4 counts from the first byte of the unit *header*, not from
    // the first DIE, so every offset handed out is the writer's own offset plus
    // the header the encoder prepends. (The unit's low_pc is patched against
    // .text for the same reason: nothing here knows its own address yet.)
    uint32_t dieOffset() const { return (uint32_t)info.size()+(uint32_t)kCuHeaderSize; }
    static std::string typeKey(Ty t,const std::vector<uint32_t>& dims){
        std::string k=tyName(t);k.push_back('#');k+=std::to_string(t.sid);
        if(!dims.empty()){k.push_back('[');for(uint32_t d:dims){k+=std::to_string(d);k.push_back(',');}k.push_back(']');}
        return k;
    }
    void name(const std::string& s){info.insert(info.end(),s.begin(),s.end());info.push_back(0);}
    void expr(const std::vector<uint8_t>& ops){dbgUleb(info,(uint64_t)ops.size());info.insert(info.end(),ops.begin(),ops.end());}
    // DW_OP_fbreg(byteOff): the variable's frame offset from DW_AT_frame_base.
    static std::vector<uint8_t> fbregOps(int byteOff){std::vector<uint8_t> e;e.push_back(0x91);dbgSleb(e,(int64_t)byteOff);return e;}
    // DW_OP_breg31 + 0: "the value of SP right now". Aster's frame has one
    // size for the whole body and SP does not move again inside it, so SP
    // itself is the frame base — no CFA rules and no .eh_frame are needed
    // to read it.
    static std::vector<uint8_t> frameBaseOps(){std::vector<uint8_t> e;e.push_back(0x8f);dbgSleb(e,0);return e;}
    // DW_OP_addr with a zeroed 8-byte operand: the linker fills it in.
    void addrOps(const std::string& symbol,int64_t addend){
        std::vector<uint8_t> e;e.push_back(0x03);for(int i=0;i<8;++i)e.push_back(0);
        const uint64_t base=info.size();
        expr(e);
        // length byte, then the opcode, then the operand
        patches.push_back({base+2,symbol,addend});
    }
    uint32_t unspecifiedRef(){
        auto it=types.find("unspecified");if(it!=types.end())return it->second;
        const uint32_t off=dieOffset();types["unspecified"]=off;
        dbgUleb(info,kAbbrUnspecified);
        return off;
    }
    uint32_t typeRef(Ty t,const std::vector<uint32_t>& dims){
        const std::string key=typeKey(t,dims);
        auto it=types.find(key);if(it!=types.end())return it->second;
        if(!dims.empty()){
            // An array of arrays: the element type is the array one dimension
            // in, so `i32[2][3]` is two elements of `i32[3]`, as in C.
            const uint32_t elem=typeRef(t,std::vector<uint32_t>(dims.begin()+1,dims.end()));
            const uint32_t off=dieOffset();types[key]=off;
            dbgUleb(info,kAbbrArray);dbgPut32(info,elem);
            dbgUleb(info,kAbbrSubrange);dbgPut32(info,dims[0]?dims[0]-1u:0u);
            dbgUleb(info,0);
            return off;
        }
        const uint32_t off=dieOffset();types[key]=off;
        if(t.k==Ty::Ptr){
            dbgUleb(info,kAbbrPointer);info.push_back(8);
            // The target may not exist yet — a ptr<S> can point at the struct
            // it is a field of — so the reference is a placeholder filled after
            // the recursive call, and `off` is recorded before it.
            const size_t at=info.size();dbgPut32(info,0);
            const uint32_t target=t.sid>=0?typeRef(Ty::ofStruct(t.sid),{}):unspecifiedRef();
            for(int i=0;i<4;++i)info[at+(size_t)i]=uint8_t(target>>(8*i));
            return off;
        }
        if(t.k==Ty::Struct){
            const StructDef& sd=structOf(t.sid);
            dbgUleb(info,sd.isUnion ? kAbbrUnion : kAbbrStruct);name(sd.name);dbgPut16(info,(uint16_t)sd.size);
            for(const StructField& f:sd.fields){
                std::vector<uint32_t> fd=f.dims;
                if(fd.empty()&&f.len>0)fd.push_back((uint32_t)f.len);
                const uint32_t mref=typeRef(f.ty,fd);
                dbgUleb(info,kAbbrMember);name(f.name);dbgPut32(info,mref);dbgPut32(info,f.offset);
            }
            dbgUleb(info,0);
            return off;
        }
        const char* nm="i32";uint8_t size=4,enc=0x05;   // DW_ATE_signed
        switch(t.k){
            case Ty::I8:   nm="i8";  size=1;enc=0x05;break;
            case Ty::I16:  nm="i16"; size=2;enc=0x05;break;
            case Ty::I32:  nm="i32"; size=4;enc=0x05;break;
            case Ty::U32:  nm="u32"; size=4;enc=0x07;break;   // DW_ATE_unsigned
            case Ty::U8:   nm="u8";  size=1;enc=0x07;break;
            case Ty::Char: nm="char";size=1;enc=0x08;break;   // v0.23.69-dev: DW_ATE_unsigned_char
            case Ty::U16:  nm="u16"; size=2;enc=0x07;break;
            case Ty::I64:  nm="i64"; size=8;enc=0x05;break;
            case Ty::U64:  nm="u64"; size=8;enc=0x07;break;   // v0.23.48-dev: DW_ATE_unsigned
            // A bool slot is four bytes wide (v0.23.2-dev), so its type says so.
            case Ty::Bool: nm="bool";size=4;enc=0x02;break;   // DW_ATE_boolean
            // v0.23.61-dev: an enum is a four-byte signed base type named after
            // its declaration, exactly like an i32 with a distinct DWARF name.
            case Ty::Enum: nm=enumNameOf(t.sid);size=4;enc=0x05;break;
            default: break;
        }
        dbgUleb(info,kAbbrBaseType);
        info.insert(info.end(),nm,nm+std::strlen(nm));info.push_back(0);
        info.push_back(size);info.push_back(enc);
        return off;
    }
};
DebugInfoBlob encodeDebugInfo(const ObjectLayout& L,
                                     const std::vector<CompiledFunction>& funcs,
                                     const std::vector<Function>& srcFuncs,
                                     const std::vector<Global>& globals,
                                     const std::string& compDir,
                                     const std::string& fileName){
    DebugInfoBlob out;
    out.abbrev=debugAbbrevTable();
    DwarfDieWriter w;
    std::map<std::string,const Function*> byName;
    for(const auto& f:srcFuncs)byName[f.name]=&f;
    std::map<std::string,const ObjectLayout::GlobalDef*> gdef;
    for(const auto& g:L.globals)gdef[g.name]=&g;
    // ---- the compilation unit ---------------------------------------------
    dbgUleb(w.info,kAbbrCu);
    const std::string producer=std::string("Aster v")+kVersion;
    w.name(producer);
    dbgPut16(w.info,1);                                    // DW_LANG_C89: a debugger's
    // C expression evaluator is what prints an i32 as an int and a struct by
    // its fields, which is exactly the reading Aster's own types want.
    w.name(fileName.empty()?std::string("<aster>"):fileName);
    w.name(compDir.empty()?std::string("."):compDir);
    dbgPut64(w.info,0);                                    // DW_AT_low_pc: patched
    w.patches.push_back({(uint64_t)w.info.size()-8,".text",0});
    dbgPut64(w.info,(uint64_t)L.ins.size()*4u);            // DW_AT_high_pc: a length
    dbgPut32(w.info,0);                                    // DW_AT_stmt_list
    // ---- every type the variables and functions below will name -----------
    // Emitted first, because a DW_FORM_ref4 is a forward offset: a DIE can
    // only point at one that already exists.
    for(const auto& f:funcs){
        auto it=byName.find(f.name);if(it==byName.end())continue;
        w.typeRef(it->second->retType,{});
        for(const DebugVar& v:f.debugVars)w.typeRef(v.ty,v.dims);
    }
    for(const auto& g:globals){
        if(g.external||g.isString||g.fromEmbed)continue;
        w.typeRef(g.ty,g.dims.empty()?(g.isArray?std::vector<uint32_t>{g.count}:std::vector<uint32_t>{}):g.dims);
    }
    // v0.23.51-dev: one DW_TAG_subroutine_type per function, emitted before
    // the subprograms that name it (a DW_FORM_ref4 is a forward offset). Its
    // DW_AT_type is the return type and its children are the formal parameters,
    // so a subprogram's DW_AT_type reads as the whole signature, not just the
    // return type.
    std::map<std::string,uint32_t> subprogType;
    for(const auto& f:funcs){
        auto it=byName.find(f.name);if(it==byName.end())continue;
        const Function& src=*it->second;
        const uint32_t off=w.dieOffset();
        // v0.23.77-dev (audit A-10): a type reference must be emitted *before*
        // the DIE that names it. typeRef() appends the type's DIE to the same
        // buffer, so calling it inside the argument list of dbgPut32 put that
        // DIE between the current DIE's attributes — the unit then parsed as
        // garbage (a parameter of array type produced a DW_AT_type that pointed
        // outside the unit, and llvm-dwarfdump --verify rejected the whole CU).
        // The warm-up pass above caches most types, but a type no earlier
        // reference asked for (ptr to an array, say) is emitted right here.
        const uint32_t retRef=w.typeRef(src.retType,{});
        std::vector<uint32_t> paramRefs;
        paramRefs.reserve(src.params.size());
        for(size_t i=0;i<src.params.size();++i)
            paramRefs.push_back(w.typeRef(src.paramTypes[i],src.paramDims[i]));
        dbgUleb(w.info,kAbbrSubroutineType);
        dbgPut32(w.info,retRef);
        for(size_t i=0;i<src.params.size();++i){
            dbgUleb(w.info,kAbbrFormalParam);
            w.name(src.params[i]);
            dbgPut32(w.info,paramRefs[i]);
        }
        dbgUleb(w.info,0);                                  // end of subroutine_type's children
        subprogType[f.name]=off;
    }
    // ---- globals: one DW_TAG_variable per object with an address ----------
    for(const auto& g:globals){
        if(g.external||g.isString||g.fromEmbed)continue;
        if(!gdef.count(g.name))continue;                   // laid out in this object
        const std::vector<uint32_t> dims=g.dims.empty()?(g.isArray?std::vector<uint32_t>{g.count}:std::vector<uint32_t>{}):g.dims;
        // v0.23.77-dev (audit A-10): the type's DIE is emitted first, outside
        // the attribute stream (see the subroutine_type note above).
        const uint32_t globalRef=w.typeRef(g.ty,dims);
        dbgUleb(w.info,kAbbrGlobalVar);
        // C-IMP-4 (§3.6): DW_AT_name keeps the source spelling; the address
        // below (w.addrOps) still names the ABI symbol.
        w.name(g.sourceName.empty()?g.name:g.sourceName);
        dbgPut32(w.info,globalRef);
        // v0.23.51-dev: a thread-local global is laid out in .tdata under its
        // __aster_tls_<name> symbol (the bare name carries no definition), so the
        // debugger's DW_OP_addr must name that symbol to land on its slot.
        w.addrOps(g.tls?("__aster_tls_"+g.name):g.name,0);
    }
    // ---- one DW_TAG_subprogram per function -------------------------------
    for(const auto& f:funcs){
        auto it=byName.find(f.name);
        if(it==byName.end())continue;                      // a synthetic routine
        const Function& src=*it->second;
        const uint64_t size=L.functions.count(f.name)?L.functions.at(f.name).second:0;
        dbgUleb(w.info,kAbbrSubprogram);
        // C-IMP-4 (§3.6): DW_AT_name keeps the source spelling; the low_pc
        // patch below still names the ABI symbol.
        w.name(src.sourceName.empty()?f.name:src.sourceName);
        dbgPut64(w.info,0);                                // DW_AT_low_pc: patched
        w.patches.push_back({(uint64_t)w.info.size()-8,f.name,0});
        dbgPut64(w.info,size);                             // DW_AT_high_pc: a length
        w.expr(DwarfDieWriter::frameBaseOps());
        // v0.23.77-dev (audit A-10): the fallback return type and every
        // variable's type are resolved before the subprogram's DIE begins.
        const uint32_t selfRef=subprogType.count(f.name)?subprogType.at(f.name):w.typeRef(src.retType,{});
        std::vector<uint32_t> varRefs;
        varRefs.reserve(f.debugVars.size());
        for(const DebugVar& v:f.debugVars)varRefs.push_back(w.typeRef(v.ty,v.dims));
        dbgPut32(w.info,selfRef);
        w.info.push_back(1);                                // DW_AT_decl_file: index 1
        dbgPut32(w.info,(uint32_t)src.line);
        for(size_t vi=0;vi<f.debugVars.size();++vi){
            const DebugVar& v=f.debugVars[vi];
            const bool param=v.isParam;
            dbgUleb(w.info,param?kAbbrParam:kAbbrLocalVar);
            w.name(v.name);
            dbgPut32(w.info,varRefs[vi]);
            w.expr(DwarfDieWriter::fbregOps(v.byteOff>=0?v.byteOff:v.slot*8));
            dbgPut32(w.info,(uint32_t)v.line);
        }
        dbgUleb(w.info,0);                                 // end of the subprogram's children
    }
    dbgUleb(w.info,0);                                     // end of the unit's children
    // ---- the unit header --------------------------------------------------
    std::vector<uint8_t> h;
    dbgPut32(h,(uint32_t)(w.info.size()+7));               // unit_length: after this field
    dbgPut16(h,4);                                         // DWARF version 4
    dbgPut32(h,0);                                         // debug_abbrev_offset
    h.push_back(8);                                        // address_size
    out.bytes=h;out.bytes.insert(out.bytes.end(),w.info.begin(),w.info.end());
    for(const auto& p:w.patches)out.patches.push_back({p.offset+kCuHeaderSize,p.symbol,p.addend});
    return out;
}
// ===========================================================================
// v0.23.33-dev: an .eh_frame section — the answer to "how do I walk this
// stack?", which .debug_info cannot give. A DIE says a local lives at
// fbreg+40; it does not say what SP was before this frame existed, and without
// that a debugger can name the frame it stopped in and nothing above it.
// Call-frame information is the second half of the same observation the last
// round was built on, and it is free for the same reason: **every Aster frame
// has one size for the whole body and SP does not move again inside it**.
// The size is the function's own — 8192 by default, smaller under
// --compact-frames, larger for a function with big local arrays — so the
// canonical frame address is one rule per function: CFA = SP + frame once
// the prologue's SUB has run, and the return address is one more: a body
// that returns stores X30 at SP + frame - 8, which is CFA - 8. There is no
// frame pointer, no push/pop bookkeeping and no variable-sized frame, so a
// function's entire unwinding table is six bytes of CFI.
//
// The layout is the one `aarch64-linux-gnu-gcc` emits, read off a real object
// rather than from a specification: a CIE with augmentation "zR" — a
// pcrel/sdata4 FDE pointer, so a shared object carries no relocation against
// its own table — and one FDE per function whose initial_location is that
// pcrel sdata4 field. In an ET_REL object the field is carried by
// R_AARCH64_PREL32 against the function's own symbol, which is the same
// patch-site idea .debug_info uses in its 32-bit PC-relative form; a static
// image and a .so write the value directly, because by then every address is
// known. The CFI program's leading byte is a nop, which is where gas puts the
// augmentation length a consumer that expects "z" will read — so both readings
// of the format agree on what follows it.
// ===========================================================================
EhFrameBlob encodeEhFrame(const ObjectLayout& L,const std::vector<CompiledFunction>& funcs){
    EhFrameBlob out;
    if(funcs.empty())return out;
    // ---- the CIE: one per object, at offset 0 --------------------------------
    std::vector<uint8_t> cie;
    ehPut32(cie,0);                                  // CIE_id: this is a CIE
    cie.push_back(1);                                // version
    cie.insert(cie.end(),{'z','R',0});               // augmentation
    cie.push_back(4);                                // code alignment: one instruction is 4 bytes
    cie.push_back(0x78);                             // data alignment: SLEB128 -8
    cie.push_back(30);                               // return address column: X30
    cie.push_back(1);                                // augmentation data length
    cie.push_back(0x1b);                             // DW_EH_PE_pcrel | DW_EH_PE_sdata4
    cie.insert(cie.end(),{0x0c,0x1f,0x00});          // DW_CFA_def_cfa: r31 (sp) ofs 0
    ehPut32(out.bytes,(uint32_t)cie.size());
    out.bytes.insert(out.bytes.end(),cie.begin(),cie.end());
    // ---- one FDE per function -----------------------------------------------
    uint64_t entryStart=out.bytes.size();
    for(const auto& f:funcs){
        const uint64_t size=L.functions.count(f.name)?L.functions.at(f.name).second:0;
        std::vector<uint8_t> body;
        // The CIE pointer is the distance backwards from this field to the CIE,
        // and the CIE starts the section — so it is this field's own offset.
        ehPut32(body,uint32_t(entryStart+4));
        const uint64_t patchAt=out.bytes.size()+4+body.size();
        ehPut32(body,0);                             // initial_location: pcrel sdata4, patched
        ehPut32(body,(uint32_t)size);                // address_range
        body.push_back(0x00);                        // the augmentation byte a "z" reader consumes
        const bool twoWord=L.frameWords.count(f.name)&&L.frameWords.at(f.name)==2u;
        body.push_back(twoWord?0x42:0x41);           // DW_CFA_advance_loc {2|1}: the frame move has run
        const uint64_t frame=L.frameBytes.count(f.name)?L.frameBytes.at(f.name):8192u;
        body.push_back(0x0e);ehUleb(body,frame);     // DW_CFA_def_cfa_offset: CFA = SP + this function's frame
        if(f.preservesRa){
            body.push_back(0x41);                    // ... and the STR X30 has run
            body.push_back(0x9e);ehUleb(body,1);     // DW_CFA_offset: r30 at CFA - 8
        }
        while(body.size()%4u!=0)body.push_back(0x00);// DW_CFA_nop: an entry is a whole number of words
        ehPut32(out.bytes,(uint32_t)body.size());
        out.bytes.insert(out.bytes.end(),body.begin(),body.end());
        out.patches.push_back({patchAt,f.name,0});
        out.fdeOffsets.push_back(entryStart);
        entryStart+=4+body.size();
    }
    return out;
}
// v0.23.33-dev: the .eh_frame_hdr rows for a table built above — one per FDE,
// naming its function rather than its address, because the writer that lays the
// table out is the one that knows where the functions ended up.
std::vector<std::pair<std::string,uint64_t>> ehFrameFdeList(const EhFrameBlob& ef){
    std::vector<std::pair<std::string,uint64_t>> out;
    for(size_t i=0;i<ef.patches.size();++i)out.push_back({ef.patches[i].symbol,i<ef.fdeOffsets.size()?ef.fdeOffsets[i]:0});
    return out;
}
void writeObject(const std::string& path,const std::vector<CompiledFunction>& funcs,const std::vector<Global>& globals,bool pic,
                 const DebugLineBlob& debugLine,const DebugInfoBlob& debugInfo,
                 const EhFrameBlob& ehFrame){
    if(funcs.empty())throw Error("cannot write an empty object");
    // In PIC mode the object keeps every source-level name (no main -> _start aliasing) and all
    // global accesses already reference the __aster_gat_<name> slot that the shared-object linker
    // materializes; main is an ordinary function so the object can be linked into a .so.
    auto nameOf=[&](const std::string& n)->std::string{return pic?n:elfNameOf(n);};
    ObjectLayout L=layoutObject(funcs,globals,false);
    const bool hasData=!L.data.empty(), hasBss=L.bssSize>0, hasRodata=!L.rodata.empty();
    // v0.23.51-dev: the thread-local block, one copy per thread. When a program
    // has `tls` globals the object carries a .tdata section holding their
    // initializers and one __aster_tls_<name> symbol each, plus a __aster_tls_block
    // symbol at offset 0; a static image links them into a PT_TLS segment.
    // v0.23.52-dev: the block is two sections. Zero-initialized thread-locals go
    // in .tbss, which is SHT_NOBITS — it occupies no file bytes, only address
    // space — the same split .data/.bss makes, applied to the per-thread block.
    const bool hasTdata=!L.tls.empty();
    const bool hasTbss=L.tbssSize>0;
    const bool hasTls=hasTdata||hasTbss;
    const bool hasDebugLine=!debugLine.bytes.empty();
    // v0.23.32-dev: .debug_info and its table of abbreviations. The three new
    // sections are numbered after every section that existed before, and only
    // when -g asked for them, so an ordinary object is unchanged byte for byte.
    const bool hasDebugInfo=!debugInfo.bytes.empty();
    uint16_t idxText=1,idxData=0,idxBss=0,idxRodata=0,next=2;
    if(hasData)idxData=next++;
    if(hasBss)idxBss=next++;
    if(hasRodata)idxRodata=next++;
    uint16_t idxDebugLine=0,idxRelaDebugLine=0,idxDebugAbbrev=0,idxDebugInfo=0,idxRelaDebugInfo=0;
    if(hasDebugLine){idxDebugLine=next++;idxRelaDebugLine=next++;}
    if(hasDebugInfo){idxDebugAbbrev=next++;idxDebugInfo=next++;idxRelaDebugInfo=next++;};
    // v0.23.33-dev: .eh_frame and its relocations, numbered after the debug
    // sections for the same reason — an ordinary object is unchanged.
    const bool hasEhFrame=!ehFrame.bytes.empty();
    uint16_t idxEhFrame=0,idxRelaEhFrame=0;
    if(hasEhFrame){idxEhFrame=next++;idxRelaEhFrame=next++;}
    uint16_t idxTdata=0;if(hasTdata)idxTdata=next++; // .tdata: the initialized part of the thread-local block
    uint16_t idxTbss=0;if(hasTbss)idxTbss=next++;    // v0.23.52-dev: .tbss, the zero-initialized part (no file bytes)
    // P5c: .rela.data, only when the unit carries address-valued
    // aggregate fields; an ordinary object is unchanged byte for byte.
    const bool hasDataRelocs=!L.dataRelocs.empty();
    uint16_t idxRelaData=0;if(hasDataRelocs)idxRelaData=next++;
    const uint16_t idxRela=next++,idxSym=next++,idxStr=next++,idxShstr=next++,shnum=next;
    std::vector<Rela> relas,relasDl,relasDi,relasEh,relasData;
    {
        size_t totalRelocs=0;
        for(const auto& f:funcs)totalRelocs+=f.relocs.size();
        relas.reserve(totalRelocs);
        relasData.reserve(L.dataRelocs.size());
    }
    std::string strtab(1,'\0');
    // Hash tables, not ordered maps (2026-12-16): every lookup here
    // is by name and output order comes from the call order /
    // explicit sort below, never from table iteration. On a 14k-
    // function TU the ordered maps' long-name compares dominated
    // writeObject. Undefined symbols are sorted after collection,
    // which is exactly the order the old std::set produced.
    std::unordered_map<std::string,uint32_t> nameOff;
    nameOff.reserve(funcs.size()+L.globals.size()+1);
    auto addName=[&](const std::string& n)->uint32_t{auto it=nameOff.find(n);if(it!=nameOff.end())return it->second;uint32_t o=(uint32_t)strtab.size();strtab+=n;strtab.push_back('\0');nameOff.emplace(n,o);return o;};
    std::unordered_set<std::string> defined;
    defined.reserve(funcs.size()+L.globals.size()+1);
    std::unordered_map<std::string,uint32_t> neededType; // 1 = OBJECT, 2 = FUNC
    neededType.reserve(funcs.size()+L.globals.size()+1);
    uint32_t nonTlsGlobals=0;for(const auto& g:L.globals)if(g.kind!=4&&g.kind!=5)++nonTlsGlobals;
    uint32_t tlsSymCount=0;for(const auto& g:L.globals)if(g.kind==4||g.kind==5)++tlsSymCount;if(hasTls)++tlsSymCount;
    for(const auto& f:funcs)defined.insert(nameOf(f.name));
    // v0.23.51-dev: thread-local globals are not defined under their bare name —
    // the codegen references __aster_tls_<name>, so that symbol (and the block
    // base) is what carries the definition. The bare name is left undefined here.
    for(const auto& g:L.globals)if(g.kind!=4&&g.kind!=5)defined.insert(g.name);
    if(hasTls){defined.insert("__aster_tls_block");for(const auto& g:L.globals)if(g.kind==4||g.kind==5)defined.insert("__aster_tls_"+g.name);}
    for(const auto& f:funcs)for(const auto& r:f.relocs){std::string n=(r.type==Codegen::kRelCall26)?nameOf(r.symbol):r.symbol;neededType[n]=(r.type==Codegen::kRelCall26)?2u:1u;}
    for(const auto& r:L.dataRelocs){if(!neededType.count(r.symbol))neededType[r.symbol]=1u;}
    std::vector<std::string> undefined;for(const auto& kv:neededType)if(!defined.count(kv.first))undefined.push_back(kv.first);
    std::sort(undefined.begin(),undefined.end());
    const uint32_t dbgSym=((hasDebugLine||hasDebugInfo)?1u:0u);
    std::vector<Sym> syms(1+funcs.size()+nonTlsGlobals+undefined.size()+dbgSym+tlsSymCount);
    std::unordered_map<std::string,uint32_t> symIndex;
    symIndex.reserve(syms.size()*2+1);
    // v0.23.66-dev: ELF orders a symbol table with every local symbol ahead of
    // every global one, and sh_info names the first global slot. The .text
    // section symbol is local (STB_LOCAL / STT_SECTION) and used to be written
    // into the slot just *before* the thread-locals — in the middle of the
    // globals — with sh_info left at 1. readelf said so outright:
    //   "local symbol 2 found at index >= .symtab's sh_info value of 1"
    // So when -g asks for the section symbol it takes slot 1, right after the
    // null entry, and the globals start at symBase = 2. dbgSym is still how many
    // extra slots the table needs; symBase is where the globals begin.
    const uint32_t symBase=1u+dbgSym;
    // A local STT_SECTION symbol for .text, so .rela.debug_line and
    // .rela.debug_info can say "the address this unit's text starts at" the
    // way any ELF object would.
    uint32_t textSymIndex=0;
    if(dbgSym){
        Sym& s=syms[1];s.name=addName(".text");s.info=0x03;s.shndx=idxText;s.value=0;s.size=0;
        symIndex[".text"]=1;textSymIndex=1;
        for(uint64_t site:debugLine.patchSites){Rela rel{};rel.offset=site;rel.info=(uint64_t)textSymIndex<<32|kRelAbs64;rel.addend=0;relasDl.push_back(rel);}
    }
    // One layout lookup per function (the reloc loop below used to
    // re-look-up the owner by name for every relocation). The
    // stored pair is L.functions' entry, so duplicate names keep
    // the historical last-definition offset/size for both symbols.
    std::vector<std::pair<uint64_t,uint64_t>> funcLayout(funcs.size());
    for(size_t i=0;i<funcs.size();++i){const auto& f=funcs[i];Sym& s=syms[symBase+i];std::string en=nameOf(f.name);s.name=addName(en);s.info=0x12;s.shndx=idxText;funcLayout[i]=L.functions.at(f.name);s.value=funcLayout[i].first;s.size=funcLayout[i].second;symIndex[en]=symBase+(uint32_t)i;}
    {uint32_t gi=0;for(size_t i=0;i<L.globals.size();++i){const auto& g=L.globals[i];if(g.kind==4||g.kind==5)continue;Sym& s=syms[symBase+funcs.size()+gi];s.name=addName(g.name);s.info=0x11;s.shndx=g.kind==1?idxData:(g.kind==3?idxRodata:idxBss);s.value=g.offset;s.size=g.size;symIndex[g.name]=(uint32_t)(symBase+funcs.size()+gi);++gi;}}
    for(size_t i=0;i<undefined.size();++i){Sym& s=syms[symBase+funcs.size()+nonTlsGlobals+i];s.name=addName(undefined[i]);s.info=(neededType.at(undefined[i])==2)?0x12:0x11;s.shndx=0;symIndex[undefined[i]]=(uint32_t)(symBase+funcs.size()+nonTlsGlobals+i);}
    // v0.23.51-dev: the thread-local symbols. Each __aster_tls_<name> lives at
    // its block offset, in .tdata (kind 4) or in .tbss (kind 5);
    // __aster_tls_block marks the block's base and spans the whole block, so a
    // static image's PT_TLS gets its size from it.
    if(hasTls){
        uint32_t ti=0;
        for(const auto& g:L.globals)if(g.kind==4||g.kind==5){const uint32_t slot=symBase+funcs.size()+nonTlsGlobals+undefined.size()+ti;Sym& s=syms[slot];s.name=addName("__aster_tls_"+g.name);s.info=0x11;s.shndx=g.kind==4?idxTdata:idxTbss;s.value=g.kind==4?g.offset:g.offset-L.tbssBase;s.size=g.size;symIndex["__aster_tls_"+g.name]=slot;++ti;}
        // The block marker: the address the entry stub points TPIDR_EL0 at. Its
        // size is its own section's, not the whole block's — an object's symbol
        // has to be in bounds of the section it names, and the block's extent
        // travels in .tdata's and .tbss's own sizes instead.
        {const uint32_t slot=symBase+funcs.size()+nonTlsGlobals+undefined.size()+ti;Sym& s=syms[slot];s.name=addName("__aster_tls_block");s.info=0x11;s.shndx=hasTdata?idxTdata:idxTbss;s.value=0;s.size=hasTdata?L.tlsSize:L.tbssSize;symIndex["__aster_tls_block"]=slot;}
    }
    for(size_t i=0;i<funcs.size();++i)for(const auto& r:funcs[i].relocs){std::string en=(r.type==Codegen::kRelCall26)?nameOf(r.symbol):r.symbol;Rela rel{};rel.offset=funcLayout[i].first+r.offset;rel.info=(uint64_t)symIndex.at(en)<<32|r.type;rel.addend=0;relas.push_back(rel);}
    // P5c: one R_AARCH64_ABS64 per address-valued .data field.
    for(const auto& r:L.dataRelocs){Rela rel{};rel.offset=r.offset;rel.info=(uint64_t)symIndex.at(r.symbol)<<32|kRelAbs64;rel.addend=r.addend;relasData.push_back(rel);}
    // v0.23.32-dev: .rela.debug_info — one R_AARCH64_ABS64 per address the unit
    // wrote as zero, against the function, global or section symbol it names.
    if(hasDebugInfo)for(const auto& p:debugInfo.patches){
        const std::string en=(p.symbol==".text")?p.symbol:nameOf(p.symbol);
        auto it=symIndex.find(en);
        if(it==symIndex.end())throw Error("internal error: .debug_info references unknown symbol '"+en+"'");
        Rela rel{};rel.offset=p.offset;rel.info=(uint64_t)it->second<<32|kRelAbs64;rel.addend=p.addend;relasDi.push_back(rel);
    }
    // v0.23.33-dev: .rela.eh_frame — one R_AARCH64_PREL32 per FDE, against the
    // function it describes. The field is a displacement from itself to the
    // function's entry, which is what a linker can add a section base to and a
    // static image can compute outright.
    if(hasEhFrame)for(const auto& p:ehFrame.patches){
        const std::string en=nameOf(p.symbol);
        auto it=symIndex.find(en);
        if(it==symIndex.end())throw Error("internal error: .eh_frame references unknown symbol '"+en+"'");
        Rela rel{};rel.offset=p.offset;rel.info=(uint64_t)it->second<<32|kRelPrel32;rel.addend=p.addend;relasEh.push_back(rel);
    }
    const std::string shstr(std::string("\0.text",6)+(hasData?std::string("\0.data",6):std::string())+(hasBss?std::string("\0.bss",5):std::string())+(hasRodata?std::string("\0.rodata",8):std::string())
        +(hasTdata?std::string("\0.tdata",7):std::string())+(hasTbss?std::string("\0.tbss",6):std::string())
        +(hasDataRelocs?std::string("\0.rela.data",11):std::string())
        +(hasDebugLine?std::string("\0.debug_line",12)+std::string("\0.rela.debug_line",18):std::string())
        +(hasDebugInfo?std::string("\0.debug_abbrev",15)+std::string("\0.debug_info",13)+std::string("\0.rela.debug_info",18):std::string())
        +(hasEhFrame?std::string("\0.eh_frame",10)+std::string("\0.rela.eh_frame",16):std::string())
        +std::string("\0.rela.text",11)+std::string("\0.symtab",8)+std::string("\0.strtab",8)+std::string("\0.shstrtab",10)+std::string("\0",1));
    auto nameAt=[&](const char* want)->uint32_t{size_t i=0;while(i<shstr.size()){std::string cur=shstr.c_str()+i;if(cur==want)return (uint32_t)i;i+=cur.size()+1;}throw Error("internal ELF layout error: missing section name");};
    auto align8=[](uint64_t n){return (n+7u)&~uint64_t(7u);};
    const uint64_t textOff=align8(sizeof(Ehdr)),textSize=L.ins.size()*4;
    uint64_t dataAlign=4,bssAlign=4;
    for(const auto& g:globals){if(g.external)continue;
        // v0.23.61-dev: the section alignment is the global's natural alignment,
        // never its size. Using tySize here made a 24-byte struct produce
        // sh_addralign=24 (not a power of two), which is not a legal ELF
        // alignment and was rejected when this object was read back.
        const uint64_t a=g.align<4?4:g.align;
        if((tyIs64(g.ty)?g.wideInit==0:g.init==0)){if(a>bssAlign)bssAlign=a;}else{if(a>dataAlign)dataAlign=a;}}
    const uint64_t dataOff=hasData?alignUp(textOff+textSize,dataAlign>8?dataAlign:8):0;
    // v0.23.71-dev: the section's own alignment, not a hard-coded 1. An
    // @embed blob that asked for 16 must find its bytes at a 16-aligned
    // address both in this object and in the image the linker builds from
    // it — parseObject reads this back and linkObjects merges with it.
    const uint64_t rodataAlign=L.rodataAlign;
    const uint64_t rodataOff=hasRodata?alignUp((hasData?dataOff+L.data.size():textOff+textSize),rodataAlign):0;
    const uint64_t afterLast=hasRodata?rodataOff+L.rodata.size():(hasData?dataOff+L.data.size():textOff+textSize);
    // v0.23.51-dev: the thread-local block sits right after the last ordinary
    // section, block aligned; debug sections and the symbol table follow it.
    // v0.23.52-dev: .tbss owns no file bytes at all — it begins where .tdata
    // ends and its size lives only in the section header, exactly like .bss.
    const uint64_t tdataOff=hasTdata?alignUp(afterLast,L.tlsAlign):0,tdataSize=L.tls.size();
    const uint64_t afterTls=hasTdata?tdataOff+tdataSize:afterLast;
    const uint64_t debugLineOff=hasDebugLine?align8(afterTls):0,debugLineSize=debugLine.bytes.size();
    const uint64_t relaDebugLineOff=hasDebugLine?align8(debugLineOff+debugLineSize):0,relaDebugLineSize=relasDl.size()*sizeof(Rela);
    const uint64_t afterDebugLine=hasDebugLine?relaDebugLineOff+relaDebugLineSize:afterTls;
    const uint64_t debugAbbrevOff=hasDebugInfo?align8(afterDebugLine):0,debugAbbrevSize=debugInfo.abbrev.size();
    const uint64_t debugInfoOff=hasDebugInfo?align8(debugAbbrevOff+debugAbbrevSize):0,debugInfoSize=debugInfo.bytes.size();
    const uint64_t relaDebugInfoOff=hasDebugInfo?align8(debugInfoOff+debugInfoSize):0,relaDebugInfoSize=relasDi.size()*sizeof(Rela);
    const uint64_t afterDebugInfo=hasDebugInfo?relaDebugInfoOff+relaDebugInfoSize:afterDebugLine;
    const uint64_t ehFrameOff=hasEhFrame?align8(afterDebugInfo):0,ehFrameSize=ehFrame.bytes.size();
    const uint64_t relaEhFrameOff=hasEhFrame?align8(ehFrameOff+ehFrameSize):0,relaEhFrameSize=relasEh.size()*sizeof(Rela);
    const uint64_t relaDataOff=hasDataRelocs?align8(hasEhFrame?relaEhFrameOff+relaEhFrameSize:afterDebugInfo):0,relaDataSize=relasData.size()*sizeof(Rela);
    const uint64_t relaOff=align8(hasDataRelocs?relaDataOff+relaDataSize:(hasEhFrame?relaEhFrameOff+relaEhFrameSize:afterDebugInfo)),relaSize=relas.size()*sizeof(Rela);
    const uint64_t symOff=align8(relaOff+relaSize),symSize=syms.size()*sizeof(Sym);
    const uint64_t strOff=symOff+symSize,shstrOff=strOff+strtab.size(),shoff=align8(shstrOff+shstr.size());
    Ehdr h{};initIdent(h,1);h.shoff=shoff;h.shentsize=sizeof(Shdr);h.shnum=shnum;h.shstrndx=idxShstr;
    std::vector<Shdr> sh(shnum);
    sh[1].name=nameAt(".text");sh[1].type=1;sh[1].flags=0x6;sh[1].offset=textOff;sh[1].size=textSize;sh[1].addralign=4;
    if(hasData){sh[idxData].name=nameAt(".data");sh[idxData].type=1;sh[idxData].flags=0x3;sh[idxData].offset=dataOff;sh[idxData].size=L.data.size();sh[idxData].addralign=dataAlign;}
    if(hasBss){sh[idxBss].name=nameAt(".bss");sh[idxBss].type=8;sh[idxBss].flags=0x3;sh[idxBss].offset=hasRodata?rodataOff+L.rodata.size():(hasData?dataOff+L.data.size():textOff+textSize);sh[idxBss].size=L.bssSize;sh[idxBss].addralign=bssAlign;}
    if(hasRodata){sh[idxRodata].name=nameAt(".rodata");sh[idxRodata].type=1;sh[idxRodata].flags=0x2;sh[idxRodata].offset=rodataOff;sh[idxRodata].size=L.rodata.size();sh[idxRodata].addralign=rodataAlign;}
    // WAT (SHF_WRITE|SHF_ALLOC|SHF_TLS) is the flag combination GNU ld gives
    // both sections, read off this machine's own compiler output. .tdata is the
    // initializer template for one thread's block and .tbss is the zeroed tail
    // of it; neither is read-only in a running thread, which is what WRITE says.
    if(hasTdata){sh[idxTdata].name=nameAt(".tdata");sh[idxTdata].type=1;sh[idxTdata].flags=0x1|0x2|0x400;sh[idxTdata].offset=tdataOff;sh[idxTdata].size=tdataSize;sh[idxTdata].addralign=L.tlsAlign;}
    if(hasTbss){sh[idxTbss].name=nameAt(".tbss");sh[idxTbss].type=8;sh[idxTbss].flags=0x1|0x2|0x400;sh[idxTbss].offset=hasTdata?tdataOff+L.tbssBase:afterTls;sh[idxTbss].size=L.tbssSize;sh[idxTbss].addralign=L.tlsAlign;}
    if(hasDebugLine){
        sh[idxDebugLine].name=nameAt(".debug_line");sh[idxDebugLine].type=1;sh[idxDebugLine].offset=debugLineOff;sh[idxDebugLine].size=debugLineSize;sh[idxDebugLine].addralign=1;
        Shdr& e0=sh[idxRelaDebugLine];e0.name=nameAt(".rela.debug_line");e0.type=4;e0.offset=relaDebugLineOff;e0.size=relaDebugLineSize;e0.link=idxSym;e0.info=idxDebugLine;e0.addralign=8;e0.entsize=sizeof(Rela);
    }
    if(hasDebugInfo){
        sh[idxDebugAbbrev].name=nameAt(".debug_abbrev");sh[idxDebugAbbrev].type=1;sh[idxDebugAbbrev].offset=debugAbbrevOff;sh[idxDebugAbbrev].size=debugAbbrevSize;sh[idxDebugAbbrev].addralign=1;
        sh[idxDebugInfo].name=nameAt(".debug_info");sh[idxDebugInfo].type=1;sh[idxDebugInfo].offset=debugInfoOff;sh[idxDebugInfo].size=debugInfoSize;sh[idxDebugInfo].addralign=1;
        Shdr& e=sh[idxRelaDebugInfo];e.name=nameAt(".rela.debug_info");e.type=4;e.offset=relaDebugInfoOff;e.size=relaDebugInfoSize;e.link=idxSym;e.info=idxDebugInfo;e.addralign=8;e.entsize=sizeof(Rela);
    }
    if(hasEhFrame){
        sh[idxEhFrame].name=nameAt(".eh_frame");sh[idxEhFrame].type=1;sh[idxEhFrame].flags=0x2;sh[idxEhFrame].offset=ehFrameOff;sh[idxEhFrame].size=ehFrameSize;sh[idxEhFrame].addralign=4;
        Shdr& e=sh[idxRelaEhFrame];e.name=nameAt(".rela.eh_frame");e.type=4;e.offset=relaEhFrameOff;e.size=relaEhFrameSize;e.link=idxSym;e.info=idxEhFrame;e.addralign=8;e.entsize=sizeof(Rela);
    }
    if(hasDataRelocs){Shdr& e=sh[idxRelaData];e.name=nameAt(".rela.data");e.type=4;e.offset=relaDataOff;e.size=relaDataSize;e.link=idxSym;e.info=idxData;e.addralign=8;e.entsize=sizeof(Rela);}
    sh[idxRela].name=nameAt(".rela.text");sh[idxRela].type=4;sh[idxRela].offset=relaOff;sh[idxRela].size=relaSize;sh[idxRela].link=idxSym;sh[idxRela].info=idxText;sh[idxRela].addralign=8;sh[idxRela].entsize=sizeof(Rela);
    // v0.23.66-dev: sh_info is the index of the first global symbol, not a
    // constant 1 — with -g the local .text section symbol occupies slot 1, so
    // the globals start at symBase. readelf checks this and warned about it.
    sh[idxSym].name=nameAt(".symtab");sh[idxSym].type=2;sh[idxSym].offset=symOff;sh[idxSym].size=symSize;sh[idxSym].link=idxStr;sh[idxSym].info=symBase;sh[idxSym].addralign=8;sh[idxSym].entsize=sizeof(Sym);
    sh[idxStr].name=nameAt(".strtab");sh[idxStr].type=3;sh[idxStr].offset=strOff;sh[idxStr].size=strtab.size();sh[idxStr].addralign=1;
    sh[idxShstr].name=nameAt(".shstrtab");sh[idxShstr].type=3;sh[idxShstr].offset=shstrOff;sh[idxShstr].size=shstr.size();sh[idxShstr].addralign=1;
    std::ofstream o(path,std::ios::binary);if(!o)throw Error("cannot create output: "+path);
    o.write((const char*)&h,sizeof h);
    // v0.23.81-dev: a failed earlier write leaves tellp() at -1, which cast
    // to uint64_t looks like a position past the target; report the write
    // failure instead of a bogus layout error.
    auto pad=[&](uint64_t target){if(!o)throw Error("failed writing output: "+path);auto pos=(uint64_t)o.tellp();if(pos>target)throw Error("internal ELF layout error");std::vector<char> z((size_t)(target-pos),0);if(!z.empty())o.write(z.data(),z.size());};
    pad(textOff);auto bytes=instructionBytes(L.ins);o.write((const char*)bytes.data(),bytes.size());
    if(hasData){pad(dataOff);o.write((const char*)L.data.data(),L.data.size());}
    if(hasRodata){pad(rodataOff);o.write((const char*)L.rodata.data(),L.rodata.size());}
    if(hasTdata){pad(tdataOff);o.write((const char*)L.tls.data(),tdataSize);}
    if(hasDebugLine){pad(debugLineOff);o.write((const char*)debugLine.bytes.data(),debugLine.bytes.size());
        pad(relaDebugLineOff);if(!relasDl.empty())o.write((const char*)relasDl.data(),relaDebugLineSize);}
    if(hasDebugInfo){pad(debugAbbrevOff);o.write((const char*)debugInfo.abbrev.data(),debugAbbrevSize);
        pad(debugInfoOff);o.write((const char*)debugInfo.bytes.data(),debugInfoSize);
        pad(relaDebugInfoOff);if(!relasDi.empty())o.write((const char*)relasDi.data(),relaDebugInfoSize);}
    if(hasEhFrame){pad(ehFrameOff);o.write((const char*)ehFrame.bytes.data(),ehFrameSize);
        pad(relaEhFrameOff);if(!relasEh.empty())o.write((const char*)relasEh.data(),relaEhFrameSize);}
    if(hasDataRelocs){pad(relaDataOff);if(!relasData.empty())o.write((const char*)relasData.data(),relaDataSize);}
    pad(relaOff);if(!relas.empty())o.write((const char*)relas.data(),relaSize);pad(symOff);o.write((const char*)syms.data(),symSize);o.write(strtab.data(),strtab.size());o.write(shstr.data(),shstr.size());pad(shoff);o.write((const char*)sh.data(),sh.size()*sizeof(Shdr));if(!o)throw Error("failed writing relocatable ELF object");
    // v0.23.81-dev (CLI-P2-2): close() flushes the stream buffer, so a full
    // disk only surfaces here for outputs smaller than the buffer (a .o is
    // ~600 bytes). Without this the destructor swallowed the ENOSPC and the
    // command exited 0. Same pattern as writeElfBytes.
    o.close();
    if(!o)throw Error("failed closing relocatable ELF object: "+path);
}
uint64_t checkedEnd(uint64_t off,uint64_t size,uint64_t total,const char* what){
    if(off>total||size>total-off) throw Error(std::string("malformed object: ")+what+" is out of bounds");
    return off+size;
}
// Section alignment is used to pad merge buffers, so it has to be a sane power
// of two. A value like 2^63 would make the padding loop try to zero that many
// bytes; ELF requires a power of two anyway, and no real input needs more than
// a page.
static bool validSectionAlign(uint64_t a){return a>=1&&a<=65536&&(a&(a-1))==0;}
// v0.23.76-dev: ELF64 treats sh_addralign 0 and 1 alike as "no alignment
// requirement". A section still needs a minimum for its own bytes, so 0 is
// normalised to that minimum rather than rejected; every other value keeps
// the original validity and minimum-size checks. .rodata already had this
// carve-out, and normalises 0 to its own minimum of 1.
static uint64_t sectionAlignOrMinimum(uint64_t a,uint64_t minimum){
    return a==0?minimum:a;
}
std::string sectionName(const std::vector<uint8_t>& file,const Shdr& shstr,uint32_t offset){
    checkedEnd(shstr.offset,shstr.size,file.size(),"section-name table");
    if(offset>=shstr.size)throw Error("malformed object: section name offset is out of bounds");
    size_t begin=(size_t)(shstr.offset+offset),end=begin;
    while(end<shstr.offset+shstr.size&&file[end]!=0)++end;
    if(end>=shstr.offset+shstr.size)throw Error("malformed object: unterminated section name");
    return std::string((const char*)&file[begin],end-begin);
}
std::string symbolName(const std::vector<uint8_t>& file,const Shdr& strtab,uint32_t offset){
    checkedEnd(strtab.offset,strtab.size,file.size(),"symbol string table");
    if(offset>=strtab.size)throw Error("malformed object: symbol name offset is out of bounds");
    size_t begin=(size_t)(strtab.offset+offset),end=begin;
    while(end<strtab.offset+strtab.size&&file[end]!=0)++end;
    if(end>=strtab.offset+strtab.size)throw Error("malformed object: unterminated symbol name");
    return std::string((const char*)&file[begin],end-begin);
}
struct ParsedSymbol { std::string name; uint64_t value=0,size=0; uint8_t info=0; uint16_t shndx=0; };
struct ParsedReloc { uint64_t offset=0; std::string symbol; uint32_t type=0; int64_t addend=0; };
// v0.23.77-dev (audit A-12): where a unit's DW_AT_stmt_list value sits.
//
// Every object carries one CU whose stmt_list is 0 — the line program starts
// at the beginning of its own .debug_line. The link concatenates those line
// sections (and the units), so a unit's offset has to become the offset of its
// own line blob in the merged section; without that patch every unit pointed at
// the first one's line table, and llvm-dwarfdump --verify reported
// "Identical DW_AT_stmt_list section offset".
//
// The offset is found by walking the unit header, the abbreviation table and
// the unit DIE's attribute list. Only the forms the writer emits are accepted;
// anything else answers false and the caller refuses the input rather than
// merging a table it cannot fix up.
static bool dwarfCuStmtListOffset(const std::vector<uint8_t>& info,const std::vector<uint8_t>& abbrev,uint64_t& out){
    auto uleb=[&](const std::vector<uint8_t>& b,size_t& q,uint64_t& v)->bool{
        v=0;unsigned shift=0;
        while(q<b.size()){const uint8_t c=b[q++];v|=(uint64_t)(c&0x7fu)<<shift;if(!(c&0x80u))return true;shift+=7u;if(shift>63u)return false;}
        return false;
    };
    if(info.size()<12||abbrev.empty())return false;
    const uint16_t ver=(uint16_t)(info[4]|(info[5]<<8));
    const uint32_t abOff=(uint32_t)info[6]|((uint32_t)info[7]<<8)|((uint32_t)info[8]<<16)|((uint32_t)info[9]<<24);
    if(ver!=4||abOff!=0)return false;          // the writer emits one v4 unit per object
    const uint8_t addrSize=info[10];
    size_t p=11;uint64_t code=0;
    if(!uleb(info,p,code)||code==0)return false;
    size_t q=0;
    while(q<abbrev.size()){
        uint64_t c=0,tag=0;
        if(!uleb(abbrev,q,c)||!uleb(abbrev,q,tag))return false;
        if(c==0&&tag==0)break;                 // end of the table
        if(q>=abbrev.size())return false;
        ++q;                                    // has_children
        std::vector<std::pair<uint64_t,uint64_t>> attrs;
        for(;;){
            uint64_t a=0,f=0;
            if(!uleb(abbrev,q,a)||!uleb(abbrev,q,f))return false;
            if(a==0&&f==0)break;
            attrs.push_back({a,f});
        }
        if(c!=code)continue;
        for(const auto& af:attrs){
            size_t size=0;
            switch(af.second){
                case 0x08:                  // DW_FORM_string
                    while(p<info.size()&&info[p]!=0)++p;
                    if(p>=info.size())return false;
                    ++p;break;
                case 0x01: size=addrSize;break;   // DW_FORM_addr
                case 0x0b: size=1;break;          // DW_FORM_data1
                case 0x05: size=2;break;          // DW_FORM_data2
                case 0x06: size=4;break;          // DW_FORM_data4
                case 0x07: size=8;break;          // DW_FORM_data8
                case 0x17: size=4;break;          // DW_FORM_sec_offset (32-bit DWARF)
                case 0x13: size=4;break;          // DW_FORM_ref4
                case 0x18:{uint64_t n=0;if(!uleb(info,p,n))return false;size=(size_t)n;break;}
                default: return false;
            }
            // v0.23.80-dev (P1-7): the old code returned here without
            // checking that the attribute's bytes fit inside the unit —
            // a truncated .debug_info put `p` within 4 bytes of the end
            // and the linker's merge wrote 4 bytes past the merged buffer
            // (see the debugStmtListOff write at the merge site). Refuse
            // the unit instead, as every other form above already does.
            // v0.23.81-dev (S-10 residual): two holes that check left.
            // A variable-length form can claim fewer than 4 bytes for the
            // field (DW_FORM_data1/string/exprloc, or DW_FORM_addr with a
            // 1-byte address_size), so `p+size` fits while the merge's
            // 4-byte write at `out` does not — the field has to hold 4
            // bytes whatever its form says. And a DW_FORM_exprloc length
            // near 2^64 wraps `p+size` past the end of the unit, so the
            // fit check is written as a subtraction that cannot wrap.
            if(p>info.size()||size>info.size()-p)return false;
            if(af.first==0x10){
                if(info.size()-p<4)return false;   // the merge writes 4 bytes at out
                out=p;return true;                  // DW_AT_stmt_list
            }
            p+=size;
            if(p>info.size())return false;
        }
        return false;
    }
    return false;
}

struct ParsedObject {
    std::vector<uint8_t> text; std::vector<uint8_t> data; std::vector<uint8_t> rodata; uint64_t bssSize=0;
    // v0.23.51-dev: the thread-local block, carried as a .tdata section (SHF_TLS)
    // so a static link places one copy per thread into a PT_TLS segment.
    // v0.23.52-dev: split in two. .tdata holds the initialized bytes; .tbss
    // (SHT_NOBITS) holds the zero-initialized tail and contributes no bytes to
    // the object at all, only a size the link turns into the part of PT_TLS that
    // is past p_filesz.
    std::vector<uint8_t> tdata; uint64_t tdataAlign=16,tbssSize=0,tbssAlign=16;
    std::vector<ParsedSymbol> symbols; std::vector<ParsedReloc> relocs;
    // P5c: address-valued .data fields from .rela.data (ABS64).
    std::vector<DataReloc> dataRelocs;
    // -g: the object's DWARF line program and the offsets in it that hold an
    // address, which the linker rewrites to the final text virtual address.
    std::vector<uint8_t> debugLine; std::vector<uint64_t> debugLinePatches;
    // v0.23.77-dev (audit A-12): where this object's DW_AT_stmt_list value
    // sits inside its .debug_info, so the link can point it at the merged
    // .debug_line offset instead of at the first unit's program.
    bool hasDebugStmtList=false; uint64_t debugStmtListOff=0;
    // v0.23.32-dev: the object's .debug_info, the abbreviation table it is read
    // against, and the addresses in it — each one naming the symbol it means,
    // because unlike a line table an address here is not always in .text.
    std::vector<uint8_t> debugInfo,debugAbbrev;
    std::vector<DebugInfoBlob::Patch> debugInfoPatches;
    // v0.23.33-dev: the object's unwind table, taken apart rather than copied —
    // one CIE, and one FDE per function reduced to what the link has to know:
    // which symbol it describes, how big it is, and the CFI program that says
    // where the frame is. The link re-emits each FDE at its own address, which
    // is the only thing about it that a link changes.
    std::vector<uint8_t> ehFrameCie;
    struct EhFrameFde { std::string symbol; int64_t addend=0; uint64_t range=0; std::vector<uint8_t> cfi; };
    std::vector<EhFrameFde> ehFrameFdes;
    uint64_t dataAlign=4,bssAlign=4,rodataAlign=1;
    bool hasStart=false; uint64_t entryOffset=0;
    int textIndex=-1,dataIndex=-1,bssIndex=-1,rodataIndex=-1,debugLineIndex=-1,relaDebugLineIndex=-1,
        debugAbbrevIndex=-1,debugInfoIndex=-1,relaDebugInfoIndex=-1,
        // v0.23.33-dev: .eh_frame is SHF_ALLOC — it has to be, because an
        // unwinder reads it out of the running image — so it needs a branch
        // here or the "unsupported allocated section" guard below rejects it.
        // v0.23.51-dev: .tdata carries the thread-local block, so it needs a
        // branch here too, before the "unsupported allocated section" guard.
        ehFrameIndex=-1,relaEhFrameIndex=-1,tlsIndex=-1,tbssIndex=-1,relaDataIndex=-1;
};
ParsedObject parseObject(const std::string& input){
    auto fileText=readFile(input);std::vector<uint8_t> file(fileText.begin(),fileText.end());
    if(file.size()<sizeof(Ehdr))throw Error(input+": input is too small to be an ELF header");
    Ehdr h{};std::memcpy(&h,file.data(),sizeof h);
    if(std::memcmp(h.ident,"\x7f""ELF",4)!=0||h.ident[4]!=2||h.ident[5]!=1||h.ident[6]!=1)throw Error(input+": input must be ELF64 little-endian version 1");
    if(h.type!=1)throw Error(input+": input must be an ET_REL relocatable object");
    if(h.machine!=183)throw Error(input+": input architecture must be AArch64");
    if(h.ehsize!=sizeof(Ehdr)||h.shentsize!=sizeof(Shdr)||h.shnum==0)throw Error(input+": unsupported or malformed ELF section-header layout");
    if(h.shstrndx>=h.shnum)throw Error(input+": malformed object: invalid section-name table index");
    uint64_t shBytes=uint64_t(h.shnum)*sizeof(Shdr);checkedEnd(h.shoff,shBytes,file.size(),"section-header table");
    std::vector<Shdr> sections(h.shnum);std::memcpy(sections.data(),file.data()+h.shoff,(size_t)shBytes);
    const Shdr& names=sections[h.shstrndx];if(names.type!=3)throw Error(input+": section-name table must be a string table");
    ParsedObject result;
    int symIndex=-1,strIndex=-1,relaIndex=-1;
    for(size_t i=0;i<sections.size();++i){const auto& sh=sections[i];if(sh.type!=8)checkedEnd(sh.offset,sh.size,file.size(),"section data");std::string n=sectionName(file,names,sh.name);
        if(n==".text"){if(result.textIndex>=0)throw Error(input+": duplicate .text section");result.textIndex=(int)i;}
        else if(n==".data"){if(result.dataIndex>=0)throw Error(input+": duplicate .data section");result.dataIndex=(int)i;}
        else if(n==".bss"){if(result.bssIndex>=0)throw Error(input+": duplicate .bss section");result.bssIndex=(int)i;}
        else if(n==".rodata"){if(result.rodataIndex>=0)throw Error(input+": duplicate .rodata section");result.rodataIndex=(int)i;}
        else if(n==".tdata"){if(result.tlsIndex>=0)throw Error(input+": duplicate .tdata section");result.tlsIndex=(int)i;}
        // v0.23.52-dev: .tbss, the zero-initialized half of the thread-local
        // block. It needs its own branch here for the same reason .tdata does —
        // it is SHF_ALLOC, so without one the "unsupported allocated section"
        // guard at the bottom of this loop would reject it.
        else if(n==".tbss"){if(result.tbssIndex>=0)throw Error(input+": duplicate .tbss section");result.tbssIndex=(int)i;}
        else if(n==".symtab"){if(symIndex>=0)throw Error(input+": duplicate .symtab section");symIndex=(int)i;}
        else if(n==".strtab"){if(strIndex>=0)throw Error(input+": duplicate .strtab section");strIndex=(int)i;}
        else if(n==".rela.text"){if(relaIndex>=0)throw Error(input+": duplicate .rela.text section");relaIndex=(int)i;}
        else if(n==".debug_line"){if(result.debugLineIndex>=0)throw Error(input+": duplicate .debug_line section");result.debugLineIndex=(int)i;}
        else if(n==".rela.debug_line"){if(result.relaDebugLineIndex>=0)throw Error(input+": duplicate .rela.debug_line section");result.relaDebugLineIndex=(int)i;}
        else if(n==".debug_abbrev"){if(result.debugAbbrevIndex>=0)throw Error(input+": duplicate .debug_abbrev section");result.debugAbbrevIndex=(int)i;}
        else if(n==".debug_info"){if(result.debugInfoIndex>=0)throw Error(input+": duplicate .debug_info section");result.debugInfoIndex=(int)i;}
        else if(n==".rela.debug_info"){if(result.relaDebugInfoIndex>=0)throw Error(input+": duplicate .rela.debug_info section");result.relaDebugInfoIndex=(int)i;}
        else if(n==".eh_frame"){if(result.ehFrameIndex>=0)throw Error(input+": duplicate .eh_frame section");result.ehFrameIndex=(int)i;}
        else if(n==".rela.eh_frame"){if(result.relaEhFrameIndex>=0)throw Error(input+": duplicate .rela.eh_frame section");result.relaEhFrameIndex=(int)i;}
        else if(n==".rela.data"){if(result.relaDataIndex>=0)throw Error(input+": duplicate .rela.data section");result.relaDataIndex=(int)i;}
        else if(sh.flags&0x2u)throw Error(input+": unsupported allocated section: "+n);
    }
    if(result.textIndex<0||symIndex<0||strIndex<0)throw Error(input+": object must contain .text, .symtab, and .strtab sections");
    const Shdr& text=sections[result.textIndex];const Shdr& sym=sections[symIndex];const Shdr& str=sections[strIndex];
    if(text.type!=1||(text.flags&0x6)!=0x6||text.addralign<4||text.size==0||text.size%4)throw Error(input+": unsupported .text section attributes");
    if(sym.type!=2||sym.entsize!=sizeof(Sym)||sym.size%sizeof(Sym)||sym.link!=(uint32_t)strIndex||sym.info>sym.size/sizeof(Sym))throw Error(input+": malformed or unsupported symbol table");
    if(str.type!=3)throw Error(input+": .strtab must be a string table");
    if(result.dataIndex>=0){const Shdr& d=sections[result.dataIndex];const uint64_t da=sectionAlignOrMinimum(d.addralign,4);if(d.type!=1||(d.flags&0x3)!=0x3||!validSectionAlign(da)||da<4||d.size%4||d.size==0)throw Error(input+": unsupported .data section attributes");result.dataAlign=da;result.data.assign(file.begin()+d.offset,file.begin()+d.offset+d.size);}
    if(result.rodataIndex>=0){const Shdr& r=sections[result.rodataIndex];if(r.type!=1||(r.flags&0x2)==0||(r.flags&0x1)!=0||r.size==0||(r.addralign!=0&&!validSectionAlign(r.addralign)))throw Error(input+": unsupported .rodata section attributes");result.rodataAlign=r.addralign<1?1:r.addralign;result.rodata.assign(file.begin()+r.offset,file.begin()+r.offset+r.size);}
    if(result.bssIndex>=0){const Shdr& b=sections[result.bssIndex];const uint64_t ba=sectionAlignOrMinimum(b.addralign,4);if(b.type!=8||(b.flags&0x3)!=0x3||!validSectionAlign(ba)||ba<4||b.size%4||b.size==0)throw Error(input+": unsupported .bss section attributes");result.bssAlign=ba;result.bssSize=b.size;}
    if(result.tlsIndex>=0){const Shdr& t=sections[result.tlsIndex];const uint64_t ta=sectionAlignOrMinimum(t.addralign,16);if(t.type!=1||(t.flags&0x2u)==0||(t.flags&0x400u)==0||!validSectionAlign(ta)||ta<4||t.size%4)throw Error(input+": unsupported .tdata section attributes");result.tdataAlign=ta;result.tdata.assign(file.begin()+t.offset,file.begin()+t.offset+t.size);}
    // v0.23.52-dev: .tbss must be SHT_NOBITS — that is the whole point of it, it
    // is the part of the per-thread block that has no bytes to carry. An object
    // whose .tbss were PROGBITS would be claiming file bytes for zeroes.
    if(result.tbssIndex>=0){const Shdr& t=sections[result.tbssIndex];const uint64_t ta=sectionAlignOrMinimum(t.addralign,16);if(t.type!=8||(t.flags&0x2u)==0||(t.flags&0x400u)==0||!validSectionAlign(ta)||ta<4||t.size%4)throw Error(input+": unsupported .tbss section attributes");result.tbssSize=t.size;
        // v0.23.66-dev: carry .tbss's alignment too. A block with no
        // initialized bytes at all used to contribute nothing to the merged
        // block's alignment, so an object whose only thread-locals were
        // zero-initialized could land the block 16 bytes off where its own
        // .tbss said it had to start.
        result.tbssAlign=ta;}
    checkedEnd(text.offset,text.size,file.size(),".text data");result.text.assign(file.begin()+text.offset,file.begin()+text.offset+text.size);
    std::vector<const std::string*> namesByIndex;
    namesByIndex.reserve(sym.size/sizeof(Sym));
    result.symbols.reserve(sym.size/sizeof(Sym));
    bool tlsMarkerSeen = false;
    for(uint64_t off=0;off<sym.size;off+=sizeof(Sym)){Sym s{};std::memcpy(&s,file.data()+sym.offset+off,sizeof s);std::string movedName=symbolName(file,str,s.name);ParsedSymbol ps{std::move(movedName),s.value,s.size,s.info,s.shndx};result.symbols.push_back(std::move(ps));namesByIndex.push_back(&result.symbols.back().name);const std::string& name=result.symbols.back().name;
        if((s.info>>4)==1&&!name.empty()&&s.shndx!=0){
            uint16_t shndx=s.shndx;
            if(shndx==(uint16_t)result.textIndex){
                if((s.info&0x0f)!=2)throw Error(input+": global symbol in .text must be a function: "+name);
                if(s.value>=text.size||s.value%4||s.size>text.size-s.value)throw Error(input+": global symbol must be defined and in bounds in .text: "+name);
                if(name=="_start"){if(result.hasStart)throw Error(input+": duplicate _start symbol");result.hasStart=true;result.entryOffset=s.value;}
            } else if(result.dataIndex>=0&&shndx==(uint16_t)result.dataIndex){
                if((s.info&0x0f)!=1)throw Error(input+": global symbol in .data must be an object: "+name);
                if(s.value%4||s.size==0||s.size%4||s.value>result.data.size()||s.size>result.data.size()-s.value)throw Error(input+": global object must be defined and in bounds in .data: "+name);
            } else if(result.rodataIndex>=0&&shndx==(uint16_t)result.rodataIndex){
                if((s.info&0x0f)!=1)throw Error(input+": global symbol in .rodata must be an object: "+name);
                if(s.size==0||s.value>result.rodata.size()||s.size>result.rodata.size()-s.value)throw Error(input+": global object must be defined and in bounds in .rodata: "+name);
            } else if(result.bssIndex>=0&&shndx==(uint16_t)result.bssIndex){
                if((s.info&0x0f)!=1)throw Error(input+": global symbol in .bss must be an object: "+name);
                if(s.value%4||s.size==0||s.size%4||s.value>result.bssSize||s.size>result.bssSize-s.value)throw Error(input+": global object must be defined and in bounds in .bss: "+name);
            } else if(result.tlsIndex>=0&&shndx==(uint16_t)result.tlsIndex){
                // v0.23.51-dev: a thread-local object — kind 4, merged into the
                // image's PT_TLS block by the linker.
                if((s.info&0x0f)!=1)throw Error(input+": global symbol in .tdata must be an object: "+name);
                if(s.value%4||s.size==0||s.size%4||s.value>result.tdata.size()||s.size>result.tdata.size()-s.value)throw Error(input+": thread-local object must be defined and in bounds in .tdata: "+name);
            } else if(result.tbssIndex>=0&&shndx==(uint16_t)result.tbssIndex){
                // v0.23.52-dev: the zero-initialized half — kind 5. Same checks
                // against .tbss's size, which is the only extent it has.
                if((s.info&0x0f)!=1)throw Error(input+": global symbol in .tbss must be an object: "+name);
                if(s.value%4||s.size==0||s.size%4||s.value>result.tbssSize||s.size>result.tbssSize-s.value)throw Error(input+": thread-local object must be defined and in bounds in .tbss: "+name);
            } else throw Error(input+": global symbol in an unsupported section: "+name);
            // The thread-local block marker is an Aster convention, not a
            // symbol the merge keeps: every input object has one and the
            // link drops the copies. Accept only the shape codegen emits, so
            // dropping it cannot also hide a malformed or misplaced marker.
            if(name=="__aster_tls_block"){
                if(tlsMarkerSeen)throw Error(input+": duplicate __aster_tls_block marker");
                tlsMarkerSeen=true;
                const bool inTdata=result.tlsIndex>=0&&shndx==(uint16_t)result.tlsIndex;
                const bool inTbss=result.tbssIndex>=0&&shndx==(uint16_t)result.tbssIndex;
                if(!inTdata&&!inTbss)throw Error(input+": __aster_tls_block must name .tdata or .tbss");
                if(s.value!=0)throw Error(input+": __aster_tls_block must be at offset 0");
                const uint64_t extent=inTdata?result.tdata.size():result.tbssSize;
                if(s.size!=extent)throw Error(input+": __aster_tls_block must span its thread-local section");
            }
        } else if((s.info>>4)==2&&!name.empty()&&s.shndx!=0){
            // STB_WEAK definitions used to be skipped by the merge, which then
            // either failed later with "undefined symbol" or silently used a
            // different definition. The link has no weak-resolution rules, so
            // say that instead of pretending the symbol is not there.
            throw Error(input+": weak symbol definitions are not supported: "+name);
        }
    }
    if(relaIndex>=0){const Shdr& rela=sections[relaIndex];result.relocs.reserve(rela.size/sizeof(Rela));if(rela.type!=4||rela.entsize!=sizeof(Rela)||rela.size%sizeof(Rela)||rela.link!=(uint32_t)symIndex||rela.info!=(uint32_t)result.textIndex)throw Error(input+": malformed .rela.text section");
        for(uint64_t off=0;off<rela.size;off+=sizeof(Rela)){Rela r{};std::memcpy(&r,file.data()+rela.offset+off,sizeof r);uint32_t si=(uint32_t)(r.info>>32),type=(uint32_t)r.info;if(type!=283&&type!=275&&type!=277&&type!=kRelTlsOff){if(type==kRelTlsTprel)throw Error(input+": R_AARCH64_TLS_TPREL64 in an input object is not supported; Aster emits its own local-exec sequence");throw Error(input+": unsupported AArch64 relocation type "+std::to_string(type));}if(si>=namesByIndex.size()||namesByIndex[si]->empty())throw Error(input+": relocation references an invalid symbol");        // v0.23.66-dev: a relocation's footprint is not always one instruction.
        // kRelTlsOff fills a MOVZ/MOVK pair — 8 bytes — so proving 4 bytes of
        // .text in bounds used to satisfy the check and not the fill: ASAN
        // catches a heap-buffer-overflow at the MOVK read (and the write just
        // after it) when the pair lands in the last four bytes of .text. Only a
        // hand-made or damaged object can put it there, but parseObject reads
        // whatever it is handed, and reading past a std::vector is undefined.
        const uint64_t need=(type==kRelTlsOff)?8u:4u;
        if(r.offset>result.text.size()||r.offset%4)
            throw Error(input+": relocation offset is out of bounds or unaligned");
        if(result.text.size()-r.offset<need)
            throw Error(input+": relocation at offset "+std::to_string(r.offset)+" needs "+
                        std::to_string(need)+" bytes of .text and only "+
                        std::to_string(result.text.size()-r.offset)+" remain");
        // v0.23.75-dev (audit A-05): this push_back was glued to the throw's
        // line, which reads as though it were part of the `if` body — the
        // statement after a throw never runs when the check fails, so it was
        // always unconditional, but -Wmisleading-indentation (and the project's
        // own -Werror gate) rejected it. Behaviour is unchanged.
        result.relocs.push_back({r.offset,*namesByIndex[si],type,r.addend});}
    }
    if(result.relaDataIndex>=0){
        if(result.dataIndex<0)throw Error(input+": .rela.data without a .data section");
        const Shdr& rela=sections[result.relaDataIndex];
        if(rela.type!=4||rela.entsize!=sizeof(Rela)||rela.size%sizeof(Rela)||rela.link!=(uint32_t)symIndex||rela.info!=(uint32_t)result.dataIndex)throw Error(input+": malformed .rela.data section");
        result.dataRelocs.reserve(rela.size/sizeof(Rela));
        for(uint64_t off=0;off<rela.size;off+=sizeof(Rela)){Rela r{};std::memcpy(&r,file.data()+rela.offset+off,sizeof r);uint32_t si=(uint32_t)(r.info>>32),type=(uint32_t)r.info;
            if(type!=kRelAbs64)throw Error(input+": unsupported relocation type "+std::to_string(type)+" in .rela.data");
            if(si>=namesByIndex.size()||namesByIndex[si]->empty())throw Error(input+": relocation references an invalid symbol");
            if(r.offset%8||r.offset>result.data.size()||result.data.size()-r.offset<8)throw Error(input+": .data relocation offset is out of bounds or unaligned");
            result.dataRelocs.push_back({r.offset,*namesByIndex[si],r.addend});}
    }
    if(result.debugLineIndex>=0){
        const Shdr& dl=sections[result.debugLineIndex];
        if(dl.type!=1||(dl.flags&0x2u))throw Error(input+": unsupported .debug_line section attributes");
        checkedEnd(dl.offset,dl.size,file.size(),".debug_line data");
        result.debugLine.assign(file.begin()+dl.offset,file.begin()+dl.offset+dl.size);
    }
    if(result.relaDebugLineIndex>=0){
        if(result.debugLineIndex<0)throw Error(input+": .rela.debug_line without a .debug_line section");
        const Shdr& rela=sections[result.relaDebugLineIndex];
        if(rela.type!=4||rela.entsize!=sizeof(Rela)||rela.size%sizeof(Rela)||rela.link!=(uint32_t)symIndex||rela.info!=(uint32_t)result.debugLineIndex)throw Error(input+": malformed .rela.debug_line section");
        for(uint64_t off=0;off<rela.size;off+=sizeof(Rela)){Rela r{};std::memcpy(&r,file.data()+rela.offset+off,sizeof r);uint32_t si=(uint32_t)(r.info>>32),type=(uint32_t)r.info;
            if(type!=kRelAbs64)throw Error(input+": unsupported relocation type "+std::to_string(type)+" in .rela.debug_line");
            if(si>=namesByIndex.size()||namesByIndex[si]->empty())throw Error(input+": relocation references an invalid symbol");
            // An address field sits wherever the variable-length header put it,
            // so there is no alignment to insist on — only bounds.
            if(r.offset>result.debugLine.size()||result.debugLine.size()-r.offset<8)throw Error(input+": .debug_line relocation offset is out of bounds");
            result.debugLinePatches.push_back(r.offset);}
        if(result.debugLinePatches.empty())throw Error(input+": malformed .debug_line: no relocatable address");
    }
    // v0.23.32-dev: .debug_info, read back with the symbol each address names.
    // The abbreviation table is shared by every unit, so the link keeps one
    // copy: all of them are byte-identical by construction.
    if(result.debugInfoIndex>=0){
        const Shdr& di=sections[result.debugInfoIndex];
        if(di.type!=1||(di.flags&0x2u))throw Error(input+": unsupported .debug_info section attributes");
        checkedEnd(di.offset,di.size,file.size(),".debug_info data");
        result.debugInfo.assign(file.begin()+di.offset,file.begin()+di.offset+di.size);
    }
    if(result.debugAbbrevIndex>=0){
        if(result.debugInfoIndex<0)throw Error(input+": .debug_abbrev without a .debug_info section");
        const Shdr& ab=sections[result.debugAbbrevIndex];
        if(ab.type!=1||(ab.flags&0x2u))throw Error(input+": unsupported .debug_abbrev section attributes");
        checkedEnd(ab.offset,ab.size,file.size(),".debug_abbrev data");
        result.debugAbbrev.assign(file.begin()+ab.offset,file.begin()+ab.offset+ab.size);
    }
    if(result.debugInfoIndex>=0){
        if(result.debugAbbrevIndex<0)throw Error(input+": .debug_info without a .debug_abbrev section");
        uint64_t slOff=0;
        if(!dwarfCuStmtListOffset(result.debugInfo,result.debugAbbrev,slOff))
            throw Error(input+": unsupported .debug_info unit (DW_AT_stmt_list not found)");
        result.hasDebugStmtList=true;result.debugStmtListOff=slOff;
    }
    if(result.relaDebugInfoIndex>=0){
        if(result.debugInfoIndex<0)throw Error(input+": .rela.debug_info without a .debug_info section");
        const Shdr& rela=sections[result.relaDebugInfoIndex];
        if(rela.type!=4||rela.entsize!=sizeof(Rela)||rela.size%sizeof(Rela)||rela.link!=(uint32_t)symIndex||rela.info!=(uint32_t)result.debugInfoIndex)throw Error(input+": malformed .rela.debug_info section");
        for(uint64_t off=0;off<rela.size;off+=sizeof(Rela)){Rela r{};std::memcpy(&r,file.data()+rela.offset+off,sizeof r);uint32_t si=(uint32_t)(r.info>>32),type=(uint32_t)r.info;
            if(type!=kRelAbs64)throw Error(input+": unsupported relocation type "+std::to_string(type)+" in .rela.debug_info");
            if(si>=namesByIndex.size()||namesByIndex[si]->empty())throw Error(input+": relocation references an invalid symbol");
            if(r.offset>result.debugInfo.size()||result.debugInfo.size()-r.offset<8)throw Error(input+": .debug_info relocation offset is out of bounds");
            result.debugInfoPatches.push_back({r.offset,*namesByIndex[si],r.addend});}
    }
    // v0.23.33-dev: .eh_frame, read back as a CIE plus one FDE per function.
    // The FDE's own address field is dropped — the link recomputes it — and
    // what replaces it is the relocation that used to fill it, matched by the
    // offset it pointed at.
    std::vector<uint8_t> ehFrameBytes;
    if(result.ehFrameIndex>=0){
        const Shdr& ef=sections[result.ehFrameIndex];
        if(ef.type!=1||(ef.flags&0x2u)==0||(ef.flags&0x1u)!=0)throw Error(input+": unsupported .eh_frame section attributes");
        checkedEnd(ef.offset,ef.size,file.size(),".eh_frame data");
        ehFrameBytes.assign(file.begin()+ef.offset,file.begin()+ef.offset+ef.size);
    }
    std::map<uint64_t,std::pair<std::string,int64_t>> ehRelocs;
    if(result.relaEhFrameIndex>=0){
        if(result.ehFrameIndex<0)throw Error(input+": .rela.eh_frame without an .eh_frame section");
        const Shdr& rela=sections[result.relaEhFrameIndex];
        if(rela.type!=4||rela.entsize!=sizeof(Rela)||rela.size%sizeof(Rela)||rela.link!=(uint32_t)symIndex||rela.info!=(uint32_t)result.ehFrameIndex)throw Error(input+": malformed .rela.eh_frame section");
        for(uint64_t off=0;off<rela.size;off+=sizeof(Rela)){Rela r{};std::memcpy(&r,file.data()+rela.offset+off,sizeof r);uint32_t si=(uint32_t)(r.info>>32),type=(uint32_t)r.info;
            if(type!=kRelPrel32)throw Error(input+": unsupported relocation type "+std::to_string(type)+" in .rela.eh_frame");
            if(si>=namesByIndex.size()||namesByIndex[si]->empty())throw Error(input+": relocation references an invalid symbol");
            if(r.offset>ehFrameBytes.size()||ehFrameBytes.size()-r.offset<4)throw Error(input+": .eh_frame relocation offset is out of bounds");
            ehRelocs[r.offset]={*namesByIndex[si],r.addend};}
    }
    if(result.ehFrameIndex>=0){
        uint64_t pos=0;
        while(pos+4<=ehFrameBytes.size()){
            uint32_t len=0;for(int i=0;i<4;++i)len|=uint32_t(ehFrameBytes[(size_t)pos+(size_t)i])<<(8*i);
            if(len==0)break;                                  // a zero-length entry ends the table
            if(len<12||len>ehFrameBytes.size()-pos-4)throw Error(input+": malformed .eh_frame: an entry overruns the section");
            uint32_t id=0;for(int i=0;i<4;++i)id|=uint32_t(ehFrameBytes[(size_t)pos+4+(size_t)i])<<(8*i);
            if(id==0){
                if(!result.ehFrameCie.empty())throw Error(input+": malformed .eh_frame: more than one CIE");
                result.ehFrameCie.assign(ehFrameBytes.begin()+pos,ehFrameBytes.begin()+pos+4+len);
            } else {
                ParsedObject::EhFrameFde f;
                for(int i=0;i<4;++i)f.range|=uint64_t(ehFrameBytes[(size_t)pos+12+(size_t)i])<<(8*i);
                f.cfi.assign(ehFrameBytes.begin()+pos+16,ehFrameBytes.begin()+pos+4+len);
                auto it=ehRelocs.find(pos+8);
                if(it==ehRelocs.end())throw Error(input+": malformed .eh_frame: an FDE has no relocation for its address");
                f.symbol=it->second.first;f.addend=it->second.second;
                result.ehFrameFdes.push_back(std::move(f));
            }
            pos+=4+(uint64_t)len;
        }
        if(result.ehFrameCie.empty())throw Error(input+": malformed .eh_frame: no CIE");
    }
    return result;
}

// Size of a named section in an in-memory ELF image (0 when absent or malformed).
uint64_t elfSectionSize(const std::vector<uint8_t>& elf,const char* want){
    if(elf.size()<sizeof(Ehdr))return 0;
    Ehdr h{};std::memcpy(&h,elf.data(),sizeof h);
    if(std::memcmp(h.ident,"\x7f""ELF",4)!=0||h.shentsize!=sizeof(Shdr)||h.shnum==0||h.shoff==0)return 0;
    const uint64_t shBytes=uint64_t(h.shnum)*sizeof(Shdr);
    if(h.shoff>elf.size()||shBytes>elf.size()-h.shoff)return 0;
    if(h.shstrndx>=h.shnum)return 0;
    std::vector<Shdr> sections(h.shnum);
    std::memcpy(sections.data(),elf.data()+h.shoff,(size_t)shBytes);
    const Shdr& names=sections[h.shstrndx];
    if(names.type!=3||names.offset>elf.size()||names.size>elf.size()-names.offset)return 0;
    for(const auto& sh:sections){
        if(sh.name>=names.size)continue;
        const char* n=(const char*)elf.data()+names.offset+sh.name;
        if(std::strcmp(n,want)==0)return sh.size;
    }
    return 0;
}

// v0.23.79-dev: bilingual project links carry the standard library and the
// program in one ET_REL object. Keep only functions reachable from _start so
// an import of a large library does not make every helper part of the image.
// This pass is deliberately conservative: debug objects and objects whose
// relocations cannot be mapped to a complete function are left untouched.
//
// v0.23.82-dev (build transparency + slimming): the same pass now covers
// shared objects too, and it prunes data as well as code, so it is a
// method/field-level dead-code elimination rather than a function-only one:
//   * Roots are the entry points the loader or the platform looks up by name
//     (_start, main, ANativeActivity_onCreate, JNI_OnLoad) plus every
//     object's __aster_init. An initializer is loader-called (DT_INIT /
//     the init chain), never called from the entry, so rooting only the
//     entry would drop a foreign TU's initializer and silently leave its
//     globals zero — the trap the old "No GC here" comment in the project
//     build warned about. Rooting every init keeps that sound while still
//     pruning everything no entry and no init can reach.
//   * Edges follow .text relocations. A PIC object addresses data and
//     function pointers through __aster_gat_<name> GOT slots, so the prefix
//     is stripped before the lookup; a direct CALL26 names the function.
//     __aster_init_next is the linker's chain placeholder, not a node.
//   * Names resolve per object first (a private string literal
//     __aster_string_N exists in many objects at once) and only then
//     globally; a cross-object reference to a duplicated name bails the
//     whole pass out instead of guessing.
//   * Data sections (.data/.rodata/.bss/.tdata/.tbss) are compacted the same
//     way as .text: only live symbols' bytes survive, packed in order with
//     each symbol kept at an alignment its original offset already proves
//     (the low set bit of the original offset, capped at the section
//     alignment). A relocation whose addend runs past its symbol,
//     overlapping symbols, or any local (non-global) defined symbol bails
//     the pass out: it only runs when the object files have exactly the
//     shape codegen emits.
//   * .rela.data address fields (P5c aggregate tables: HAL ops tables,
//     .t vtable values, the event registry) are data-to-symbol edges: a
//     live .data object's reloc targets are marked live, compaction
//     remaps each kept reloc's offset by its owner symbol's move, and a
//     dead owner's relocs are dropped with it. A reloc whose slot lies
//     outside every .data symbol, or two relocs on one slot, is a shape
//     this pass does not model: the whole pass bails out and names the
//     slot instead of guessing (gc-sections, 2026-12-13; before this the
//     mere presence of .rela.data skipped pruning entirely, which made
//     gc a no-op for every build-t-apk link carrying the HAL tables).
//   * Debug objects (.debug_line/.debug_info/.eh_frame) still bail out
//     entirely: pruning .text under a line program would invalidate DWARF.
struct GcStats {
    size_t functionsTotal=0, functionsKept=0, dataTotal=0, dataKept=0;
    size_t dataRelocsTotal=0, dataRelocsKept=0;
    uint64_t textBytesTotal=0, textBytesKept=0, dataBytesTotal=0, dataBytesKept=0, bssBytesTotal=0, bssBytesKept=0;
    // v0.23.82-dev: the pass bailed out and pruned nothing (debug objects,
    // or an object shape it does not understand). Callers report this as a
    // skip: without it the kept counts stay 0 and --verbose would claim
    // "kept 0/N functions" for a .so that still holds all N.
    bool skipped=false; std::string skipReason;
    std::set<std::string> keptNames;
    std::map<std::string,std::string> keepReasons;
    std::map<std::string,uint64_t> keepSizes;
    std::map<std::string,int> keepSections;
    std::set<std::string> weakPrunedNames;
    // Weak-patch NOP sites as (object index, offset in that
    // object's final .text), for NOP compaction in the writer.
    std::vector<std::pair<size_t,uint64_t>> weakNopSites;
    int linkUnitHits=0, linkUnitMisses=0;
};
// Incremental link units (2026-12-16): a parsed object plus the
// gc graph built over it (nodes, name index, relocs bucketed by
// owner), keyed by the object's content hash and held in a
// process-resident cache. build-t-apk links the same program +
// runtime objects three times per edit build (two joint
// fixpoint iterations + the register-filtered final link) and
// only the small register object changes between them; before
// this, every link re-parsed the multi-MB program object and
// rebuilt the 47k-node graph. A unit is pristine and shared:
// prune reads it and produces compacted copies holding only
// live symbols/bytes/relocs, so a cached unit is never mutated
// by a link and the next link (or the next daemon build in the
// same process) reuses it as-is. The cache key is supplied by
// the caller (content hash of the object bytes / program-object
// marker key); a miss parses and builds exactly as the old
// whole-object path did, so bytes cannot change -- only who
// pays the parse+graph cost. Bounded: the cache clears when it
// would grow past a handful of units (units in flight stay
// alive through the caller's shared_ptrs).
struct LinkUnit {
    ParsedObject obj;
    struct Node {
        size_t symIndex = 0;
        std::string_view name;
        uint64_t start = 0, size = 0;
        int section = 0;
        bool isFunc = false;
    };
    std::vector<Node> nodes;
    std::vector<size_t> sorted;  // node indices by (section, start)
    std::unordered_map<std::string_view, size_t> byName;
    std::vector<int64_t> nodeOfSym;  // symbol index -> node or -1
    std::vector<std::vector<size_t>> relocsByNode;
    std::vector<std::vector<size_t>> dataRelocsByNode;
    // Text reloc offset -> reloc index (last wins, as the
    // per-link map this replaces): the weak-site ADRP/ADD pair
    // check probes it per candidate site.
    std::unordered_map<uint64_t, size_t> relocByOffset;
    std::vector<size_t> dataRelocOwner;  // per dataReloc, node or SIZE_MAX
    bool valid = true;
    bool debugSkip = false;
    std::string dataSlotSkip;  // duplicate/unowned .data slot reason
    size_t functionsTotal = 0, dataTotal = 0, dataRelocsTotal = 0;
    uint64_t textBytesTotal = 0, dataBytesTotal = 0,
             bssBytesTotal = 0;
};
static std::shared_ptr<LinkUnit> buildLinkUnit(ParsedObject&& parsed) {
    auto unit = std::make_shared<LinkUnit>();
    unit->obj = std::move(parsed);
    ParsedObject& obj = unit->obj;
    if (!obj.debugLine.empty() || !obj.debugInfo.empty() ||
        !obj.ehFrameFdes.empty()) {
        unit->debugSkip = true;
        return unit;
    }
    unit->dataRelocsTotal = obj.dataRelocs.size();
    unit->nodeOfSym.assign(obj.symbols.size(), -1);
    unit->nodes.reserve(obj.symbols.size());
    unit->byName.reserve(obj.symbols.size() * 2 + 1);
    for (size_t si = 0; si < obj.symbols.size(); ++si) {
        const auto& s = obj.symbols[si];
        if (s.shndx != 0 && (s.info >> 4) == 0 && !s.name.empty() &&
            ((s.info & 0xfu) == 1 || (s.info & 0xfu) == 2)) {
            if (std::getenv("ASTER_GC_DEBUG"))
                std::fprintf(stderr, "gc-debug local %s\n", s.name.c_str());
            unit->valid = false;
        }
        if ((s.info >> 4) != 1 || s.name.empty() || s.shndx == 0)
            continue;
        if (s.name == "__aster_tls_block") continue;
        int section = -1;
        bool isFunc = false;
        if (s.shndx == (uint16_t)obj.textIndex) {
            if ((s.info & 0xfu) != 2) { unit->valid = false; continue; }
            section = 0; isFunc = true;
        } else if (obj.dataIndex >= 0 &&
                   s.shndx == (uint16_t)obj.dataIndex) {
            if ((s.info & 0xfu) != 1) { unit->valid = false; continue; }
            section = 1;
        } else if (obj.bssIndex >= 0 &&
                   s.shndx == (uint16_t)obj.bssIndex) {
            if ((s.info & 0xfu) != 1) { unit->valid = false; continue; }
            section = 2;
        } else if (obj.rodataIndex >= 0 &&
                   s.shndx == (uint16_t)obj.rodataIndex) {
            if ((s.info & 0xfu) != 1) { unit->valid = false; continue; }
            section = 3;
        } else if (obj.tlsIndex >= 0 &&
                   s.shndx == (uint16_t)obj.tlsIndex) {
            if ((s.info & 0xfu) != 1) { unit->valid = false; continue; }
            section = 4;
        } else if (obj.tbssIndex >= 0 &&
                   s.shndx == (uint16_t)obj.tbssIndex) {
            if ((s.info & 0xfu) != 1) { unit->valid = false; continue; }
            section = 5;
        } else { unit->valid = false; continue; }
        const uint64_t extent =
            section == 0 ? obj.text.size()
            : section == 1 ? obj.data.size()
            : section == 2 ? obj.bssSize
            : section == 3 ? obj.rodata.size()
            : section == 4 ? obj.tdata.size() : obj.tbssSize;
        if (s.size == 0 || s.value > extent ||
            s.size > extent - s.value) {
            if (std::getenv("ASTER_GC_DEBUG"))
                std::fprintf(stderr, "gc-debug extent %s size=%llu val=%llu ext=%llu\n",
                             s.name.c_str(), (unsigned long long)s.size,
                             (unsigned long long)s.value,
                             (unsigned long long)extent);
            unit->valid = false;
            continue;
        }
        if (isFunc && s.value % 4) { unit->valid = false; continue; }
        const size_t index = unit->nodes.size();
        unit->nodes.push_back(
            {si, s.name, s.value, s.size, section, isFunc});
        unit->nodeOfSym[si] = static_cast<int64_t>(index);
        if (!unit->byName.emplace(std::string_view(s.name), index)
                 .second)
            unit->valid = false;
        if (isFunc) {
            unit->functionsTotal++;
            unit->textBytesTotal += s.size;
        } else {
            unit->dataTotal++;
            if (section == 2 || section == 5)
                unit->bssBytesTotal += s.size;
            else
                unit->dataBytesTotal += s.size;
        }
    }
    // Nodes sorted by (section, start). Codegen-shaped objects
    // already list each section's symbols in ascending start
    // order, so a stable partition by section plus an ascending
    // check per section replaces the O(n log n) sort on the
    // 47k-node program unit; a section that is not ascending
    // (foreign object) is sorted in place. For a valid unit
    // starts are unique within a section (equal starts overlap
    // and mark it invalid below), so the result is exactly the
    // full sort's result.
    unit->sorted.resize(unit->nodes.size());
    {
        size_t counts[6] = {};
        for (const auto& n : unit->nodes) counts[n.section]++;
        size_t cursor[6];
        size_t at = 0;
        for (int s = 0; s < 6; ++s) {
            cursor[s] = at;
            at += counts[s];
        }
        for (size_t i = 0; i < unit->nodes.size(); ++i)
            unit->sorted[cursor[unit->nodes[i].section]++] = i;
        at = 0;
        for (int s = 0; s < 6; ++s) {
            const size_t begin = at, end = at + counts[s];
            bool ascending = true;
            for (size_t k = begin + 1; k < end; ++k)
                if (unit->nodes[unit->sorted[k]].start <
                    unit->nodes[unit->sorted[k - 1]].start) {
                    ascending = false;
                    break;
                }
            if (!ascending)
                std::sort(unit->sorted.begin() + begin,
                          unit->sorted.begin() + end,
                          [&](size_t a, size_t b) {
                              return unit->nodes[a].start <
                                     unit->nodes[b].start;
                          });
            at = end;
        }
    }
    for (size_t k = 1; k < unit->sorted.size(); ++k) {
        const auto& p = unit->nodes[unit->sorted[k - 1]];
        const auto& c = unit->nodes[unit->sorted[k]];
        if (p.section == c.section && c.start < p.start + p.size) {
            if (std::getenv("ASTER_GC_DEBUG"))
                std::fprintf(stderr, "gc-debug overlap %s+%llu %s\n",
                             std::string(p.name).c_str(),
                             (unsigned long long)p.size,
                             std::string(c.name).c_str());
            unit->valid = false;
        }
    }
    // Owner lookup by binary search over the sorted node list
    // (section, then start): the linear scans this replaces were
    // O(relocs x functions) -- 11 s of a 70 s template build.
    auto ownerOf = [&](int section, uint64_t offset,
                       uint64_t need) -> size_t {
        size_t lo = 0, hi = unit->sorted.size();
        while (lo < hi) {
            const size_t mid = lo + (hi - lo) / 2;
            const auto& n = unit->nodes[unit->sorted[mid]];
            if (n.section < section ||
                (n.section == section && n.start <= offset))
                lo = mid + 1;
            else
                hi = mid;
        }
        if (lo == 0) return SIZE_MAX;
        const auto& n = unit->nodes[unit->sorted[lo - 1]];
        if (n.section != section) return SIZE_MAX;
        if (offset > n.start + n.size ||
            need > n.start + n.size - offset)
            return SIZE_MAX;
        return unit->sorted[lo - 1];
    };
    // Hinted owner lookup: relocs arrive grouped by owner in
    // ascending offset order (codegen emits them per function),
    // so the previous owner usually contains the next reloc too.
    // The hint is only trusted when it is provably the node the
    // binary search would return (it contains the slot and no
    // later same-section node starts at or before the offset),
    // so overlapping-symbol shapes resolve exactly as before.
    auto ownerOfHint = [&](int section, uint64_t offset,
                           uint64_t need, size_t& hintPos) -> size_t {
        if (hintPos != SIZE_MAX && hintPos < unit->sorted.size()) {
            const auto& n = unit->nodes[unit->sorted[hintPos]];
            if (n.section == section && n.start <= offset &&
                offset <= n.start + n.size &&
                need <= n.start + n.size - offset) {
                bool laterStarts = false;
                if (hintPos + 1 < unit->sorted.size()) {
                    const auto& next =
                        unit->nodes[unit->sorted[hintPos + 1]];
                    laterStarts = next.section == section &&
                                  next.start <= offset;
                }
                if (!laterStarts) return unit->sorted[hintPos];
            }
        }
        const size_t owner = ownerOf(section, offset, need);
        if (owner != SIZE_MAX) {
            // Recover the sorted position for the next hint by
            // searching the (section, start) key; starts are
            // unique among non-overlapping nodes, and on overlap
            // the hint check above simply misses next time.
            size_t lo = 0, hi = unit->sorted.size();
            const auto& on = unit->nodes[owner];
            while (lo < hi) {
                const size_t mid = lo + (hi - lo) / 2;
                const auto& n = unit->nodes[unit->sorted[mid]];
                if (n.section < on.section ||
                    (n.section == on.section &&
                     n.start < on.start))
                    lo = mid + 1;
                else
                    hi = mid;
            }
            hintPos = lo < unit->sorted.size() &&
                              unit->sorted[lo] == owner
                          ? lo
                          : SIZE_MAX;
        } else {
            hintPos = SIZE_MAX;
        }
        return owner;
    };
    // Relocs bucketed by owner node, in object order: the
    // worklist and weak-site scans then touch exactly the
    // relocs the old whole-object scans filtered to, in the
    // same order (keep reasons and patch order are byte-visible
    // in size reports). The ownerless-reloc validity check rides
    // this same pass (it used to be a separate ownerOf sweep).
    unit->relocsByNode.assign(unit->nodes.size(), {});
    unit->dataRelocsByNode.assign(unit->nodes.size(), {});
    unit->relocByOffset.reserve(obj.relocs.size() * 2 + 1);
    {
        size_t hintPos = SIZE_MAX;
        for (size_t ri = 0; ri < obj.relocs.size(); ++ri) {
            const auto& r = obj.relocs[ri];
            unit->relocByOffset[r.offset] = ri;
            const uint64_t need = r.type == kRelTlsOff ? 8u : 4u;
            const size_t owner =
                ownerOfHint(0, r.offset, need, hintPos);
            if (owner == SIZE_MAX) {
                if (std::getenv("ASTER_GC_DEBUG"))
                    std::fprintf(stderr, "gc-debug ownerless reloc off=%llu sym=%s\n",
                                 (unsigned long long)r.offset, r.symbol.c_str());
                unit->valid = false;
            }
            else
                unit->relocsByNode[owner].push_back(ri);
        }
    }
    // Every .rela.data slot must sit wholly inside exactly one
    // .data symbol (its owner): a slot in padding between
    // symbols, or two relocs on one slot, bails the pass out
    // naming the first such slot and target, in object order.
    unit->dataRelocOwner.reserve(obj.dataRelocs.size());
    {
        std::unordered_set<uint64_t> dataSlots;
        dataSlots.reserve(obj.dataRelocs.size() * 2 + 1);
        size_t hintPos = SIZE_MAX;
        for (size_t ri = 0; ri < obj.dataRelocs.size(); ++ri) {
            const auto& r = obj.dataRelocs[ri];
            const size_t owner =
                ownerOfHint(1, r.offset, 8, hintPos);
            unit->dataRelocOwner.push_back(owner);
            if (owner != SIZE_MAX)
                unit->dataRelocsByNode[owner].push_back(ri);
            if (!unit->dataSlotSkip.empty()) continue;
            if (!dataSlots.insert(r.offset).second) {
                unit->dataSlotSkip =
                    "duplicate .data relocation at offset " +
                    std::to_string(r.offset) + " (target '" +
                    r.symbol + "'), nothing pruned";
            } else if (owner == SIZE_MAX) {
                unit->dataSlotSkip =
                    ".data relocation at offset " +
                    std::to_string(r.offset) + " (target '" +
                    r.symbol +
                    "') lies outside every .data symbol, "
                    "nothing pruned";
            }
        }
    }
    return unit;
}
static std::map<std::string, std::shared_ptr<LinkUnit>>&
linkUnitCache() {
    static std::map<std::string, std::shared_ptr<LinkUnit>> cache;
    return cache;
}
static std::mutex& linkUnitCacheMutex() {
    static std::mutex mutex;
    return mutex;
}
// LRU order for the bounded cache (2026-12-16): the old policy
// cleared the whole cache when a 13th unit arrived. That was
// safe while every unit could be re-parsed from its object
// file, but an in-memory program unit has no file to fall back
// to, and a daemon build inserts program+runtime+register units
// into a cache previous builds may have filled: clear-all could
// evict the program unit between the joint-link iterations of
// the same build. Evicting least-recently-used first keeps the
// current build's handful of units (touched every iteration)
// resident; the bound is unchanged.
static std::deque<std::string>& linkUnitCacheOrder() {
    static std::deque<std::string> order;
    return order;
}
static void linkUnitCacheTouch(const std::string& key) {
    // Caller holds linkUnitCacheMutex.
    auto& order = linkUnitCacheOrder();
    for (auto it = order.begin(); it != order.end(); ++it)
        if (*it == key) { order.erase(it); break; }
    order.push_back(key);
}
static void linkUnitCacheStore(
        const std::string& key,
        const std::shared_ptr<LinkUnit>& unit) {
    std::lock_guard<std::mutex> lock(linkUnitCacheMutex());
    linkUnitCache()[key] = unit;
    linkUnitCacheTouch(key);
    while (linkUnitCache().size() > 12) {
        const std::string oldest = linkUnitCacheOrder().front();
        linkUnitCacheOrder().pop_front();
        linkUnitCache().erase(oldest);
    }
}
static std::shared_ptr<LinkUnit> linkUnitCacheFind(
        const std::string& key) {
    std::lock_guard<std::mutex> lock(linkUnitCacheMutex());
    auto it = linkUnitCache().find(key);
    if (it == linkUnitCache().end()) return nullptr;
    linkUnitCacheTouch(key);
    return it->second;
}
// Resolve one input object to its link unit: cache hit by the
// caller-supplied content key, else parse + build (and store
// under the key when one was supplied). hit/miss counters feed
// the build log so an edit build can show which objects were
// actually re-parsed.
static std::shared_ptr<LinkUnit> linkUnitFor(
        const std::string& input, const std::string& key,
        int& hits, int& misses) {
    if (!key.empty()) {
        if (auto hit = linkUnitCacheFind(key)) {
            hits++;
            return hit;
        }
    }
    misses++;
    auto unit = buildLinkUnit(parseObject(input));
    if (!key.empty()) linkUnitCacheStore(key, unit);
    return unit;
}
// Flat open-addressing name table (perf-energy6-joint):
// the in-memory object builder's defined/needed name sets
// were unordered_set/map with a node allocation per name
// (~10k names, hashed twice through the shard merge),
// which was most of write-object on an edit build. Keys
// are views into funcs/globals; values overwrite on put
// (neededType's last-reloc-wins rule); iteration is slot
// order, which no consumer depends on (undefined is
// sorted after collection).
struct FlatNameMap {
    struct Slot {
        std::string_view key;
        uint32_t value = 0;
        bool used = false;
    };
    std::vector<Slot> slots;
    size_t count = 0;
    static uint64_t hash(std::string_view key) {
        uint64_t h = 1469598103934665603ull ^ key.size();
        const uint8_t* p =
            reinterpret_cast<const uint8_t*>(key.data());
        size_t n = key.size();
        while (n >= 8) {
            uint64_t w;
            std::memcpy(&w, p, 8);
            h = (h ^ w) * 1099511628211ull;
            p += 8;
            n -= 8;
        }
        if (n) {
            uint64_t w = 0;
            std::memcpy(&w, p, n);
            h = (h ^ w) * 1099511628211ull;
        }
        h ^= h >> 29;
        h *= 0xbf58476d1ce4e5b9ull;
        h ^= h >> 32;
        return h;
    }
    void reserve(size_t want) {
        size_t cap = 16;
        while (cap < want * 2) cap <<= 1;
        if (cap <= slots.size()) return;
        std::vector<Slot> old = std::move(slots);
        slots.assign(cap, Slot{});
        count = 0;
        for (const Slot& sl : old)
            if (sl.used) put(sl.key, sl.value);
    }
    void put(std::string_view key, uint32_t value) {
        if (slots.empty()) reserve(16);
        if ((count + 1) * 2 > slots.size())
            reserve(count + 1);
        const size_t mask = slots.size() - 1;
        size_t at = size_t(hash(key)) & mask;
        while (slots[at].used) {
            if (slots[at].key == key) {
                slots[at].value = value;
                return;
            }
            at = (at + 1) & mask;
        }
        slots[at] = {key, value, true};
        count++;
    }
    const uint32_t* find(std::string_view key) const {
        if (slots.empty()) return nullptr;
        const size_t mask = slots.size() - 1;
        size_t at = size_t(hash(key)) & mask;
        while (slots[at].used) {
            if (slots[at].key == key) return &slots[at].value;
            at = (at + 1) & mask;
        }
        return nullptr;
    }
    bool countKey(std::string_view key) const {
        return find(key) != nullptr;
    }
    size_t size() const { return count; }
};

// In-memory program object (2026-12-16, see linker.h): the
// ParsedObject parseObject(writeObject(funcs, globals, pic))
// would produce, built directly. Every field mirrors the file
// round trip, including the parts that look like quirks:
//   * section indices in writeObject's numbering (text=1, then
//     data/bss/rodata/tdata/tbss/rela.data as present);
//   * symbol order: null, functions, non-TLS globals, undefined
//     sorted by name, TLS globals, __aster_tls_block marker;
//   * duplicate function names take the last definition's
//     offset/size (L.functions), for symbols and reloc bases;
//   * undefined type is the last reloc's kind (call = FUNC),
//     with .rela.data only filling a name no text reloc named;
//   * alignment fields keep parseObject's defaults when the
//     section is absent (data/bss 4, rodata 1, tdata/tbss 16).
// Shapes parseObject rejects (empty/zero-size symbols, bad
// alignments, unsupported or out-of-bounds relocations,
// duplicate _start) throw here instead, fail-closed: bypassing
// the file must not widen what the linker accepts.
static ParsedObject buildParsedObjectInMemory(
        const std::vector<CompiledFunction>& funcs,
        const std::vector<Global>& globals, bool pic) {
    if (funcs.empty()) throw Error("cannot write an empty object");
    auto nameOf = [&](const std::string& n) -> std::string_view {
        // writeObject's nameOf, as a view: only main renames, and
        // only off PIC, so no renamed copy needs storage.
        if (!pic && n == "main") return "_start";
        return n;
    };
    LinkTimer objTimer;
    ObjectLayout L = layoutObject(funcs, globals, false);
    objTimer.mark("obj-layout");
    const bool hasData = !L.data.empty(), hasBss = L.bssSize > 0,
               hasRodata = !L.rodata.empty();
    const bool hasTdata = !L.tls.empty(), hasTbss = L.tbssSize > 0;
    const bool hasTls = hasTdata || hasTbss;
    const bool hasDataRelocs = !L.dataRelocs.empty();
    // writeObject's section numbering without debug/eh sections.
    uint16_t next = 2;
    const int textIndex = 1;
    const int dataIndex = hasData ? next++ : -1;
    const int bssIndex = hasBss ? next++ : -1;
    const int rodataIndex = hasRodata ? next++ : -1;
    const int tlsIndex = hasTdata ? next++ : -1;
    const int tbssIndex = hasTbss ? next++ : -1;
    const int relaDataIndex = hasDataRelocs ? next++ : -1;
    // Section alignments exactly as writeObject derives them.
    uint64_t dataAlign = 4, bssAlign = 4;
    for (const auto& g : globals) {
        if (g.external) continue;
        const uint64_t a = g.align < 4 ? 4 : g.align;
        if ((tyIs64(g.ty) ? g.wideInit == 0 : g.init == 0)) {
            if (a > bssAlign) bssAlign = a;
        } else {
            if (a > dataAlign) dataAlign = a;
        }
    }
    const uint64_t textSize = uint64_t(L.ins.size()) * 4;
    // parseObject's section-attribute checks, on the same values.
    if (textSize == 0)
        throw Error("in-memory object: unsupported .text section attributes");
    if (hasData && (!validSectionAlign(dataAlign) || dataAlign < 4 ||
                    L.data.size() % 4))
        throw Error("in-memory object: unsupported .data section attributes");
    if (hasRodata && !validSectionAlign(L.rodataAlign))
        throw Error("in-memory object: unsupported .rodata section attributes");
    if (hasBss && (!validSectionAlign(bssAlign) || bssAlign < 4 ||
                   L.bssSize % 4))
        throw Error("in-memory object: unsupported .bss section attributes");
    if (hasTdata && (!validSectionAlign(L.tlsAlign) ||
                     L.tlsAlign < 4 || L.tls.size() % 4))
        throw Error("in-memory object: unsupported .tdata section attributes");
    if (hasTbss && (!validSectionAlign(L.tlsAlign) ||
                    L.tlsAlign < 4 || L.tbssSize % 4))
        throw Error("in-memory object: unsupported .tbss section attributes");
    if (hasDataRelocs && !hasData)
        throw Error("in-memory object: .rela.data without a .data section");

    // Defined / needed name sets as views into funcs/globals
    // (TLS symbol names are constructed first so their views
    // stay valid; the vector is reserved before any view taken).
    std::vector<std::string> tlsNames;
    size_t tlsCount = 0, nonTlsCount = 0, totalRelocs = 0;
    for (const auto& g : L.globals)
        (g.kind == 4 || g.kind == 5) ? ++tlsCount : ++nonTlsCount;
    for (const auto& f : funcs) totalRelocs += f.relocs.size();
    tlsNames.reserve(tlsCount);
    for (const auto& g : L.globals)
        if (g.kind == 4 || g.kind == 5)
            tlsNames.push_back("__aster_tls_" + g.name);
    FlatNameMap defined;
    defined.reserve(funcs.size() + L.globals.size() + 1);
    FlatNameMap neededType;
    neededType.reserve(funcs.size() + L.globals.size() + 1);
    {
        // Sharded name-set build (2026-12-16 change-parallel):
        // each shard collects its slice of defined names and
        // needed types; the serial merge in shard order
        // preserves neededType's last-reloc-wins rule exactly
        // (a later shard's assignment overwrites an earlier
        // one's, as the serial walk's later reloc did).
        const size_t shards = static_cast<size_t>(
            std::max(1, std::min(linkJobs(), 8)));
        std::vector<FlatNameMap> shardDefined(shards);
        std::vector<FlatNameMap> shardNeeded(shards);
        linkParallelFor(shards, 1, [&](size_t shard) {
            auto& localDefined = shardDefined[shard];
            auto& localNeeded = shardNeeded[shard];
            const size_t fBegin = funcs.size() * shard / shards;
            const size_t fEnd =
                funcs.size() * (shard + 1) / shards;
            const size_t gBegin =
                L.globals.size() * shard / shards;
            const size_t gEnd =
                L.globals.size() * (shard + 1) / shards;
            localDefined.reserve((fEnd - fBegin) +
                                 (gEnd - gBegin) + 1);
            localNeeded.reserve((fEnd - fBegin) * 2 + 1);
            for (size_t i = fBegin; i < fEnd; i++)
                localDefined.put(nameOf(funcs[i].name), 1);
            for (size_t i = gBegin; i < gEnd; i++)
                if (L.globals[i].kind != 4 &&
                    L.globals[i].kind != 5)
                    localDefined.put(L.globals[i].name, 1);
            for (size_t i = fBegin; i < fEnd; i++)
                for (const auto& r : funcs[i].relocs) {
                    const std::string_view n =
                        r.type == Codegen::kRelCall26
                            ? nameOf(r.symbol)
                            : std::string_view(r.symbol);
                    localNeeded.put(
                        n, r.type == Codegen::kRelCall26 ? 2u : 1u);
                }
        });
        if (shards == 1) {
            defined = std::move(shardDefined[0]);
            neededType = std::move(shardNeeded[0]);
        } else {
            for (size_t shard = 0; shard < shards; shard++) {
                for (const auto& sl : shardDefined[shard].slots)
                    if (sl.used) defined.put(sl.key, 1);
                for (const auto& sl : shardNeeded[shard].slots)
                    if (sl.used)
                        neededType.put(sl.key, sl.value);
            }
        }
    }
    if (hasTls) {
        defined.put("__aster_tls_block", 1);
        for (const auto& n : tlsNames) defined.put(n, 1);
    }
    for (const auto& r : L.dataRelocs)
        if (!neededType.countKey(r.symbol))
            neededType.put(r.symbol, 1u);
    std::vector<std::string_view> undefined;
    undefined.reserve(neededType.size());
    for (const auto& sl : neededType.slots)
        if (sl.used && !defined.countKey(sl.key))
            undefined.push_back(sl.key);
    std::sort(undefined.begin(), undefined.end());
    objTimer.mark("obj-names");

    ParsedObject result;
    result.textIndex = textIndex;
    result.dataIndex = dataIndex;
    result.bssIndex = bssIndex;
    result.rodataIndex = rodataIndex;
    result.tlsIndex = tlsIndex;
    result.tbssIndex = tbssIndex;
    result.relaDataIndex = relaDataIndex;
    result.text = instructionBytes(L.ins);
    if (hasData) {
        result.data = std::move(L.data);
        result.dataAlign = dataAlign;
    }
    if (hasRodata) {
        result.rodata = std::move(L.rodata);
        result.rodataAlign = L.rodataAlign;
    }
    if (hasBss) {
        result.bssSize = L.bssSize;
        result.bssAlign = bssAlign;
    }
    if (hasTdata) {
        result.tdata = std::move(L.tls);
        result.tdataAlign = L.tlsAlign;
    }
    if (hasTbss) {
        result.tbssSize = L.tbssSize;
        result.tbssAlign = L.tlsAlign;
    }
    // Symbol table fill by slot (2026-12-16 change-parallel):
    // the table order is fixed (null, functions, non-TLS
    // globals, undefined sorted, TLS globals, tls block), so
    // each section fills its pre-sized slots in parallel.
    // Bounds errors rethrow for the lowest slot index; the
    // duplicate-_start check runs as a serial name scan
    // first (in a double-error object either named error is
    // fail-closed; the serial order between the two is not
    // preserved).
    const size_t symbolCount = 1 + funcs.size() + nonTlsCount +
                               undefined.size() + tlsCount +
                               (hasTls ? 1 : 0);
    result.symbols.assign(symbolCount, ParsedSymbol{});
    std::vector<uint64_t> funcOff(funcs.size());
    for (const auto& f : funcs) {
        if (nameOf(f.name) != "_start") continue;
        if (result.hasStart)
            throw Error("in-memory object: duplicate _start symbol");
        result.hasStart = true;
        result.entryOffset = L.functions.at(f.name).first;
    }
    linkParallelFor(funcs.size(), 256, [&](size_t i) {
        const auto& f = funcs[i];
        const auto entry = L.functions.at(f.name);
        funcOff[i] = entry.first;
        const std::string_view en = nameOf(f.name);
        if (entry.first >= textSize || entry.first % 4 ||
            entry.second > textSize - entry.first)
            throw Error("in-memory object: global symbol must be "
                        "defined and in bounds in .text: " +
                        std::string(en));
        result.symbols[1 + i] = {std::string(en), entry.first,
                                 entry.second, 0x12,
                                 static_cast<uint16_t>(textIndex)};
    });
    {
        std::vector<size_t> nonTlsIdx;
        nonTlsIdx.reserve(nonTlsCount);
        for (size_t i = 0; i < L.globals.size(); i++)
            if (L.globals[i].kind != 4 && L.globals[i].kind != 5)
                nonTlsIdx.push_back(i);
        const size_t base = 1 + funcs.size();
        linkParallelFor(nonTlsIdx.size(), 256, [&](size_t k) {
            const auto& g = L.globals[nonTlsIdx[k]];
            const int index = g.kind == 1   ? dataIndex
                              : g.kind == 3 ? rodataIndex
                                            : bssIndex;
            const uint64_t extent = g.kind == 1   ? result.data.size()
                                    : g.kind == 3 ? result.rodata.size()
                                                  : result.bssSize;
            if (index < 0) {
                // No section was emitted for this kind (an empty
                // rodata global alone): writeObject leaves idxRodata
                // at 0, so the symbol lands with shndx 0 and
                // parseObject's bounds checks never see it. Mirror
                // that instead of inventing a stricter shape.
                result.symbols[base + k] = {g.name, g.offset,
                                            g.size, 0x11, 0};
                return;
            }
            // parseObject: rodata symbols may sit at any byte
            // offset; data/bss symbols are 4-aligned, non-empty,
            // in bounds.
            if (g.size == 0 || g.offset > extent ||
                g.size > extent - g.offset ||
                (g.kind != 3 && g.offset % 4))
                throw Error("in-memory object: global object must be "
                            "defined and in bounds: " +
                            g.name);
            result.symbols[base + k] = {
                g.name, g.offset, g.size, 0x11,
                static_cast<uint16_t>(index)};
        });
    }
    {
        const size_t base = 1 + funcs.size() + nonTlsCount;
        linkParallelFor(undefined.size(), 256, [&](size_t k) {
            const std::string_view n = undefined[k];
            result.symbols[base + k] = {
                std::string(n), 0, 0,
                static_cast<uint8_t>(
                    *neededType.find(n) == 2 ? 0x12
                                                            : 0x11),
                0};
        });
    }
    if (hasTls) {
        std::vector<size_t> tlsIdx;
        tlsIdx.reserve(tlsCount);
        for (size_t i = 0; i < L.globals.size(); i++)
            if (L.globals[i].kind == 4 || L.globals[i].kind == 5)
                tlsIdx.push_back(i);
        const size_t base = 1 + funcs.size() + nonTlsCount +
                            undefined.size();
        linkParallelFor(tlsIdx.size(), 256, [&](size_t k) {
            const auto& g = L.globals[tlsIdx[k]];
            const uint64_t value =
                g.kind == 4 ? g.offset : g.offset - L.tbssBase;
            const uint64_t extent =
                g.kind == 4 ? result.tdata.size() : result.tbssSize;
            if (value % 4 || g.size == 0 || value > extent ||
                g.size > extent - value)
                throw Error("in-memory object: thread-local object "
                            "must be defined and in bounds: " +
                            g.name);
            result.symbols[base + k] = {
                tlsNames[k], value, g.size, 0x11,
                static_cast<uint16_t>(g.kind == 4 ? tlsIndex
                                                   : tbssIndex)};
        });
        result.symbols[base + tlsCount] = {
            "__aster_tls_block", 0,
            hasTdata ? L.tlsSize : L.tbssSize, 0x11,
            static_cast<uint16_t>(hasTdata ? tlsIndex : tbssIndex)};
    }
    objTimer.mark("obj-symbols");
    // Reloc fill by prefix offset (2026-12-16
    // change-parallel): function order fixes each reloc's
    // slot, so fills run in parallel; errors rethrow for
    // the lowest function index, as the serial walk's
    // first error.
    result.relocs.assign(totalRelocs, ParsedReloc{});
    {
        std::vector<size_t> relocBase(funcs.size());
        size_t at = 0;
        for (size_t i = 0; i < funcs.size(); i++) {
            relocBase[i] = at;
            at += funcs[i].relocs.size();
        }
        linkParallelFor(funcs.size(), 256, [&](size_t i) {
            size_t slot = relocBase[i];
            for (const auto& r : funcs[i].relocs) {
                const std::string_view en =
                    r.type == Codegen::kRelCall26
                        ? nameOf(r.symbol)
                        : std::string_view(r.symbol);
                if (r.type != 283 && r.type != 275 &&
                    r.type != 277 && r.type != kRelTlsOff) {
                    if (r.type == kRelTlsTprel)
                        throw Error(
                            "in-memory object: "
                            "R_AARCH64_TLS_TPREL64 in an input "
                            "object is not supported; Aster "
                            "emits its own local-exec sequence");
                    throw Error(
                        "in-memory object: unsupported AArch64 "
                        "relocation type " +
                        std::to_string(r.type));
                }
                if (en.empty())
                    throw Error("in-memory object: relocation "
                                "references an invalid symbol");
                const uint64_t need = r.type == kRelTlsOff ? 8u : 4u;
                const uint64_t offset = funcOff[i] + r.offset;
                if (offset % 4 || offset > textSize ||
                    textSize - offset < need)
                    throw Error(
                        "in-memory object: relocation at "
                        "offset " +
                        std::to_string(offset) + " needs " +
                        std::to_string(need) +
                        " bytes of .text and only " +
                        std::to_string(offset > textSize
                                           ? 0
                                           : textSize - offset) +
                        " remain");
                result.relocs[slot++] = {offset, std::string(en),
                                         r.type, 0};
            }
        });
    }
    result.dataRelocs.reserve(L.dataRelocs.size());
    for (const auto& r : L.dataRelocs) {
        if (r.symbol.empty())
            throw Error("in-memory object: relocation references "
                        "an invalid symbol");
        if (r.offset % 8 || r.offset > result.data.size() ||
            result.data.size() - r.offset < 8)
            throw Error("in-memory object: .data relocation "
                        "offset is out of bounds or unaligned");
        result.dataRelocs.push_back(r);
    }
    objTimer.mark("obj-relocs");
    return result;
}
std::string registerInMemoryObject(
        const std::vector<CompiledFunction>& funcs,
        const std::vector<Global>& globals, bool pic,
        const std::string& key) {
    std::string useKey = key;
    if (useKey.empty()) {
        static std::atomic<uint64_t> counter{0};
        useKey = "inmem:" +
                 std::to_string(counter.fetch_add(1)) + ":" +
                 std::to_string(static_cast<long long>(::getpid()));
    } else if (linkUnitCacheFind(useKey)) {
        return useKey;
    }
    LinkTimer objTimer;
    auto parsed = buildParsedObjectInMemory(funcs, globals, pic);
    objTimer.mark("obj-build");
    auto unit = buildLinkUnit(std::move(parsed));
    objTimer.mark("obj-graph");
    linkUnitCacheStore(useKey, unit);
    return useKey;
}
static GcStats pruneLinkUnits(
        const std::vector<std::shared_ptr<LinkUnit>>& units,
        const std::vector<std::string>& entryRoots,
        const std::set<std::string>& weakNames,
        std::vector<ParsedObject>& compacted) {
    LinkTimer pruneTimer;
    GcStats stats;
    compacted.clear();
    auto pristineCopies = [&]() {
        compacted.clear();
        for (const auto& unit : units)
            compacted.push_back(unit->obj);
    };
    // Totals accumulate in object order; a debug object bails
    // with only the earlier objects counted, exactly as the
    // whole-object pass reported it.
    for (const auto& unit : units) {
        if (unit->debugSkip) {
            stats.skipped = true;
            stats.skipReason =
                "debug info present, DWARF mapping preserved";
            pristineCopies();
            return stats;
        }
        stats.functionsTotal += unit->functionsTotal;
        stats.dataTotal += unit->dataTotal;
        stats.dataRelocsTotal += unit->dataRelocsTotal;
        stats.textBytesTotal += unit->textBytesTotal;
        stats.dataBytesTotal += unit->dataBytesTotal;
        stats.bssBytesTotal += unit->bssBytesTotal;
    }
    for (const auto& unit : units) {
        if (!unit->dataSlotSkip.empty()) {
            stats.skipped = true;
            stats.skipReason = unit->dataSlotSkip;
            pristineCopies();
            return stats;
        }
    }
    bool valid = true;
    for (const auto& unit : units)
        if (!unit->valid) valid = false;
    std::vector<size_t> base(units.size());
    size_t totalNodes = 0;
    for (size_t i = 0; i < units.size(); ++i) {
        base[i] = totalNodes;
        totalNodes += units[i]->nodes.size();
    }
    // Global name resolution: a name defined exactly once across
    // all units resolves to that node; defined more than once
    // (and not local to the referencing unit) is ambiguous and
    // bails the pass, as before. Probing the other units'
    // byName indexes directly replaces a merged 47k-entry map
    // rebuilt on every link: a link has a handful of units, so
    // the extra probes cost less than the merge.
    std::unordered_set<std::string_view> weakView;
    weakView.reserve(weakNames.size() * 2 + 1);
    for (const auto& w : weakNames) weakView.insert(w);
    auto resolve = [&](size_t oi,
                       const std::string& raw) -> size_t {
        std::string_view s = raw;
        if (s.compare(0, 12, "__aster_gat_") == 0) s = s.substr(12);
        if (s == "__aster_init_next") return SIZE_MAX;
        auto it = units[oi]->byName.find(s);
        if (it != units[oi]->byName.end())
            return base[oi] + it->second;
        size_t found = SIZE_MAX;
        for (size_t oj = 0; oj < units.size(); ++oj) {
            if (oj == oi) continue;
            auto jt = units[oj]->byName.find(s);
            if (jt == units[oj]->byName.end()) continue;
            if (found != SIZE_MAX) {
                if (std::getenv("ASTER_GC_DEBUG"))
                    std::fprintf(stderr, "gc-debug ambiguous %s\n",
                                 std::string(s).c_str());
                valid = false;
                return SIZE_MAX;
            }
            found = base[oj] + jt->second;
        }
        return found;
    };
    auto nodeAt = [&](size_t global) -> const LinkUnit::Node& {
        size_t oi = units.size() - 1;
        while (oi > 0 && base[oi] > global) --oi;
        return units[oi]->nodes[global - base[oi]];
    };
    std::vector<char> live(totalNodes, 0);
    std::vector<std::string> reasons(totalNodes);
    std::vector<size_t> work;
    auto markLive = [&](size_t ni, const std::string& why) {
        if (!live[ni]) {
            live[ni] = 1;
            reasons[ni] = why;
            work.push_back(ni);
        }
    };
    for (size_t oi = 0; oi < units.size(); ++oi) {
        auto it = units[oi]->byName.find("__aster_init");
        if (it != units[oi]->byName.end())
            markLive(base[oi] + it->second, "root:__aster_init");
    }
    for (const auto& root : entryRoots)
        for (size_t oi = 0; oi < units.size(); ++oi) {
            auto it = units[oi]->byName.find(root);
            if (it != units[oi]->byName.end())
                markLive(base[oi] + it->second, "root:" + root);
        }
    while (!work.empty()) {
        const size_t ni = work.back();
        work.pop_back();
        size_t oi = units.size() - 1;
        while (oi > 0 && base[oi] > ni) --oi;
        const size_t local = ni - base[oi];
        const auto& unit = units[oi];
        const auto& n = unit->nodes[local];
        if (n.isFunc) {
            for (size_t ri : unit->relocsByNode[local]) {
                const ParsedReloc& r = unit->obj.relocs[ri];
                const size_t target = resolve(oi, r.symbol);
                if (target == SIZE_MAX) continue;
                if (r.addend < 0 ||
                    (uint64_t)r.addend > nodeAt(target).size) {
                    if (std::getenv("ASTER_GC_DEBUG"))
                        std::fprintf(stderr, "gc-debug addend %s add=%lld size=%llu\n",
                                     r.symbol.c_str(), (long long)r.addend,
                                     (unsigned long long)nodeAt(target).size);
                    valid = false;
                }
                // Weak edge: taking a weak symbol's address
                // does not root it; only a direct call (or a
                // root / init) does. See gcWeak in linker.h.
                if (r.type != 283 &&
                    weakView.count(nodeAt(target).name))
                    continue;
                markLive(target,
                         std::string(n.name) +
                             (r.type == 283 ? " via call"
                                            : " via address"));
            }
        } else if (n.section == 1) {
            // Data-to-symbol edges: a live table keeps its
            // targets (vtable thunks, HAL ops functions,
            // descriptor strings). An unresolved target is an
            // import: no node to mark, the reloc itself is
            // kept below.
            for (size_t ri : unit->dataRelocsByNode[local]) {
                const DataReloc& r = unit->obj.dataRelocs[ri];
                const size_t target = resolve(oi, r.symbol);
                if (target == SIZE_MAX) continue;
                if (r.addend < 0 ||
                    (uint64_t)r.addend > nodeAt(target).size) {
                    if (std::getenv("ASTER_GC_DEBUG"))
                        std::fprintf(stderr, "gc-debug addend %s add=%lld size=%llu\n",
                                     r.symbol.c_str(), (long long)r.addend,
                                     (unsigned long long)nodeAt(target).size);
                    valid = false;
                }
                if (weakView.count(nodeAt(target).name)) continue;
                markLive(target,
                         std::string(n.name) + " via data-table");
            }
        }
    }
    pruneTimer.mark("gc-worklist");
    if (!valid) {
        stats.skipped = true;
        stats.skipReason = "unexpected object shape, nothing pruned";
        pristineCopies();
        return stats;
    }
    for (size_t oi = 0; oi < units.size(); ++oi)
        for (size_t local = 0; local < units[oi]->nodes.size();
             ++local) {
            const size_t ni = base[oi] + local;
            if (!live[ni]) continue;
            const auto& n = units[oi]->nodes[local];
            const std::string key(n.name);
            stats.keptNames.insert(key);
            if (!stats.keepReasons.count(key))
                stats.keepReasons[key] = reasons[ni];
            stats.keepSizes[key] += n.size;
            stats.keepSections[key] = n.section;
            if (n.isFunc) {
                stats.functionsKept++;
                stats.textBytesKept += n.size;
            } else {
                stats.dataKept++;
                if (n.section == 2 || n.section == 5)
                    stats.bssBytesKept += n.size;
                else
                    stats.dataBytesKept += n.size;
            }
        }
    // Weak sites: every address-taken reference from live
    // code/data to a weak symbol that stayed dead is patched to
    // null. All sites are validated before any byte changes; a
    // shape this pass does not model skips the whole pass
    // naming the symbol (objects untouched), never a guessed
    // patch.
    std::vector<std::set<uint64_t>> weakDropRelocs(units.size());
    struct WeakPatch {
        size_t object;
        uint64_t offset;
        bool hasLdr;
        uint32_t rd;
    };
    std::vector<WeakPatch> patches;
    struct DataZero { size_t object; size_t owner; uint64_t offset; };
    std::vector<DataZero> dataZero;
    if (!weakNames.empty()) {
        for (size_t oi = 0; oi < units.size(); ++oi)
            for (size_t local = 0;
                 local < units[oi]->nodes.size(); ++local) {
                const auto& n = units[oi]->nodes[local];
                if (!live[base[oi] + local] &&
                    weakView.count(n.name))
                    stats.weakPrunedNames.insert(
                        std::string(n.name));
            }
        for (size_t oi = 0; oi < units.size(); ++oi) {
            const auto& unit = units[oi];
            const ParsedObject& obj = unit->obj;
            for (size_t local = 0; local < unit->nodes.size();
                 ++local) {
                const auto& n = unit->nodes[local];
                if (!live[base[oi] + local]) continue;
                if (n.isFunc) {
                    for (size_t ri : unit->relocsByNode[local]) {
                        const ParsedReloc& r = obj.relocs[ri];
                        if (r.type == 283) continue;
                        if (4 > n.start + n.size - r.offset)
                            continue;
                        // The resolved node's name is the
                        // symbol name (minus the GOT prefix),
                        // so a non-weak name can skip resolve.
                        std::string_view sym = r.symbol;
                        if (sym.compare(0, 12, "__aster_gat_") == 0)
                            sym = sym.substr(12);
                        if (!weakView.count(sym)) continue;
                        const size_t target =
                            resolve(oi, r.symbol);
                        if (target == SIZE_MAX || live[target])
                            continue;
                        if (!weakView.count(nodeAt(target).name))
                            continue;
                        if (r.type != 275) continue;
                        auto addIt =
                            unit->relocByOffset.find(r.offset + 4);
                        if (addIt == unit->relocByOffset.end() ||
                            obj.relocs[addIt->second].type != 277 ||
                            obj.relocs[addIt->second].symbol !=
                                r.symbol) {
                            stats.skipped = true;
                            stats.skipReason =
                                "weak symbol '" +
                                std::string(nodeAt(target).name) +
                                "' address site is not an "
                                "ADRP/ADD pair, nothing pruned";
                            pristineCopies();
                            return stats;
                        }
                        auto wordAt = [&](uint64_t off) -> uint32_t {
                            if (off + 4 > obj.text.size()) return 0;
                            uint32_t w = 0;
                            for (int k = 0; k < 4; ++k)
                                w |= uint32_t(
                                         obj.text[(size_t)off + k])
                                     << (k * 8);
                            return w;
                        };
                        const uint32_t adrp = wordAt(r.offset),
                                       add = wordAt(r.offset + 4);
                        // Size2: any destination register, not
                        // only x16 (codegen materializes into
                        // the temporary that consumes the
                        // address).
                        const uint32_t rd = adrp & 31u;
                        if ((adrp & 0x9f000000u) != 0x90000000u ||
                            rd == 31u ||
                            (add & 0xff8003ffu) !=
                                (0x91000000u | (rd << 5) | rd)) {
                            stats.skipped = true;
                            stats.skipReason =
                                "weak symbol '" +
                                std::string(nodeAt(target).name) +
                                "' address site is not ADRP Rd / "
                                "ADD Rd,Rd, nothing pruned";
                            pristineCopies();
                            return stats;
                        }
                        patches.push_back(
                            {oi, r.offset,
                             wordAt(r.offset + 8) ==
                                 (0xf9400000u | (rd << 5) | rd),
                             rd});
                        weakDropRelocs[oi].insert(r.offset);
                        weakDropRelocs[oi].insert(r.offset + 4);
                    }
                } else if (n.section == 1) {
                    for (size_t ri :
                         unit->dataRelocsByNode[local]) {
                        const DataReloc& r = obj.dataRelocs[ri];
                        std::string_view sym = r.symbol;
                        if (sym.compare(0, 12, "__aster_gat_") == 0)
                            sym = sym.substr(12);
                        if (!weakView.count(sym)) continue;
                        const size_t target =
                            resolve(oi, r.symbol);
                        if (target == SIZE_MAX || live[target])
                            continue;
                        if (!weakView.count(nodeAt(target).name))
                            continue;
                        dataZero.push_back({oi, local, r.offset});
                    }
                }
            }
        }
        if (!valid) {
            stats.skipped = true;
            stats.skipReason =
                "unexpected object shape, nothing pruned";
            pristineCopies();
            return stats;
        }
    }
    pruneTimer.mark("gc-weak-scan");
    // Compaction: build each unit's output object from live
    // nodes only, in the same order the in-place pass produced
    // (text segments in start order, data symbols packed in
    // sorted order, relocs in original object order).
    compacted.resize(units.size());
    for (size_t oi = 0; oi < units.size(); ++oi) {
        const auto& unit = units[oi];
        const ParsedObject& obj = unit->obj;
        ParsedObject& out = compacted[oi];
        out.dataAlign = obj.dataAlign;
        out.bssAlign = obj.bssAlign;
        out.rodataAlign = obj.rodataAlign;
        out.tdataAlign = obj.tdataAlign;
        out.tbssAlign = obj.tbssAlign;
        out.hasStart = obj.hasStart;
        out.entryOffset = obj.entryOffset;
        out.textIndex = obj.textIndex;
        out.dataIndex = obj.dataIndex;
        out.bssIndex = obj.bssIndex;
        out.rodataIndex = obj.rodataIndex;
        out.debugLineIndex = obj.debugLineIndex;
        out.relaDebugLineIndex = obj.relaDebugLineIndex;
        out.debugAbbrevIndex = obj.debugAbbrevIndex;
        out.debugInfoIndex = obj.debugInfoIndex;
        out.relaDebugInfoIndex = obj.relaDebugInfoIndex;
        out.ehFrameIndex = obj.ehFrameIndex;
        out.relaEhFrameIndex = obj.relaEhFrameIndex;
        out.tlsIndex = obj.tlsIndex;
        out.tbssIndex = obj.tbssIndex;
        out.relaDataIndex = obj.relaDataIndex;
        out.bssSize = obj.bssSize;
        out.tbssSize = obj.tbssSize;
        auto isLive = [&](size_t local) {
            return live[base[oi] + local] != 0;
        };
        // --- .text: keep live functions, remap, drop dead
        // relocations.
        std::vector<uint64_t> newValue(unit->nodes.size(), 0);
        {
            std::vector<size_t> funcs;
            for (size_t ni : unit->sorted)
                if (unit->nodes[ni].isFunc) funcs.push_back(ni);
            if (!funcs.empty()) {
                bool changed = !weakDropRelocs[oi].empty();
                for (size_t ni : funcs)
                    if (!isLive(ni)) { changed = true; break; }
                if (changed) {
                    struct Segment {
                        uint64_t oldStart = 0, oldEnd = 0,
                                 newStart = 0;
                    };
                    std::vector<Segment> segments;
                    std::vector<uint8_t> text;
                    for (size_t ni : funcs) {
                        const auto& f = unit->nodes[ni];
                        if (!isLive(ni)) continue;
                        segments.push_back(
                            {f.start, f.start + f.size,
                             text.size()});
                        text.insert(text.end(),
                                    obj.text.begin() + f.start,
                                    obj.text.begin() + f.start +
                                        f.size);
                        newValue[ni] =
                            segments.back().newStart;
                    }
                    auto remap = [&](uint64_t old) -> uint64_t {
                        size_t lo = 0, hi = segments.size();
                        while (lo < hi) {
                            const size_t mid = lo + (hi - lo) / 2;
                            if (segments[mid].oldStart <= old)
                                lo = mid + 1;
                            else
                                hi = mid;
                        }
                        if (lo == 0) return UINT64_MAX;
                        const Segment& s = segments[lo - 1];
                        if (old < s.oldEnd)
                            return s.newStart + (old - s.oldStart);
                        return UINT64_MAX;
                    };
                    std::vector<size_t> keptRelocs;
                    for (size_t ni : funcs) {
                        if (!isLive(ni)) continue;
                        for (size_t ri : unit->relocsByNode[ni])
                            keptRelocs.push_back(ri);
                    }
                    std::sort(keptRelocs.begin(),
                              keptRelocs.end());
                    for (size_t ri : keptRelocs) {
                        const ParsedReloc& r = obj.relocs[ri];
                        if (weakDropRelocs[oi].count(r.offset))
                            continue;
                        const uint64_t mapped = remap(r.offset);
                        if (mapped == UINT64_MAX) continue;
                        ParsedReloc copy = r;
                        copy.offset = mapped;
                        out.relocs.push_back(std::move(copy));
                    }
                    for (const auto& p : patches) {
                        if (p.object != oi) continue;
                        const uint64_t at = remap(p.offset);
                        if (at == UINT64_MAX) continue;
                        auto putWord = [&](uint64_t off,
                                           uint32_t w) {
                            for (int k = 0; k < 4; ++k)
                                text[(size_t)off + k] =
                                    uint8_t(w >> (k * 8));
                        };
                        putWord(at, 0xd2800000u | p.rd);
                        putWord(at + 4, 0xd503201fu);
                        if (p.hasLdr) putWord(at + 8, 0xd503201fu);
                        stats.weakNopSites.push_back({oi, at + 4});
                        if (p.hasLdr)
                            stats.weakNopSites.push_back(
                                {oi, at + 8});
                    }
                    out.text = std::move(text);
                } else {
                    out.text = obj.text;
                    out.relocs = obj.relocs;
                    for (size_t ni : funcs)
                        newValue[ni] = unit->nodes[ni].start;
                }
            } else {
                out.text = obj.text;
                out.relocs = obj.relocs;
            }
        }
        // --- data sections: pack live symbols in order,
        // keeping each at an alignment its original offset
        // already proves.
        auto compactData = [&](int section,
                               const std::vector<uint8_t>* bytes,
                               std::vector<uint8_t>* outBytes,
                               uint64_t* totalSize,
                               uint64_t sectionAlign) {
            std::vector<size_t> liveNodes;
            bool any = false;
            for (size_t ni : unit->sorted) {
                if (unit->nodes[ni].section != section) continue;
                any = true;
                if (isLive(ni)) liveNodes.push_back(ni);
            }
            if (!any) {
                if (bytes && outBytes) *outBytes = *bytes;
                return;
            }
            if (liveNodes.empty()) {
                if (outBytes) outBytes->clear();
                if (totalSize) *totalSize = 0;
                return;
            }
            std::vector<uint8_t> kept;
            uint64_t cur = 0;
            for (size_t ni : liveNodes) {
                const auto& n = unit->nodes[ni];
                uint64_t align = sectionAlign;
                if (n.start > 0) {
                    const uint64_t low = n.start & (~n.start + 1);
                    if (low < align) align = low;
                }
                const uint64_t off = alignUp(cur, align);
                if (bytes) {
                    if (kept.size() < off)
                        kept.resize((size_t)off, 0);
                    kept.insert(kept.end(),
                                bytes->begin() + n.start,
                                bytes->begin() + n.start + n.size);
                }
                newValue[ni] = off;
                cur = off + n.size;
            }
            if (outBytes) *outBytes = std::move(kept);
            if (totalSize) *totalSize = cur;
        };
        compactData(1, obj.dataIndex >= 0 ? &obj.data : nullptr,
                    &out.data, nullptr, obj.dataAlign);
        // Remap .rela.data slots by their owner symbol's move;
        // a dead owner's relocs die with it.
        if (!obj.dataRelocs.empty()) {
            std::vector<size_t> keptIdx;
            for (size_t local = 0; local < unit->nodes.size();
                 ++local) {
                if (!isLive(local)) continue;
                for (size_t ri : unit->dataRelocsByNode[local])
                    keptIdx.push_back(ri);
            }
            std::sort(keptIdx.begin(), keptIdx.end());
            for (size_t ri : keptIdx) {
                const DataReloc& r = obj.dataRelocs[ri];
                const size_t owner = unit->dataRelocOwner[ri];
                if (owner == SIZE_MAX) continue;
                const size_t target = resolve(oi, r.symbol);
                const bool weakDead =
                    target != SIZE_MAX && !live[target] &&
                    weakView.count(nodeAt(target).name);
                if (weakDead) continue;
                DataReloc copy = r;
                copy.offset = newValue[owner] +
                              (r.offset -
                               unit->nodes[owner].start);
                out.dataRelocs.push_back(std::move(copy));
            }
            stats.dataRelocsKept += out.dataRelocs.size();
            // Weak data slots zeroed at their compacted offset.
            for (const auto& z : dataZero) {
                if (z.object != oi) continue;
                const uint64_t at =
                    newValue[z.owner] +
                    (z.offset - unit->nodes[z.owner].start);
                for (int k = 0; k < 8; ++k)
                    if (at + k < out.data.size())
                        out.data[(size_t)at + k] = 0;
            }
        }
        compactData(3, obj.rodataIndex >= 0 ? &obj.rodata : nullptr,
                    &out.rodata, nullptr, obj.rodataAlign);
        compactData(4, obj.tlsIndex >= 0 ? &obj.tdata : nullptr,
                    &out.tdata, nullptr, obj.tdataAlign);
        compactData(2, nullptr, nullptr,
                    obj.bssIndex >= 0 ? &out.bssSize : nullptr,
                    obj.bssAlign);
        compactData(5, nullptr, nullptr,
                    obj.tbssIndex >= 0 ? &out.tbssSize : nullptr,
                    obj.tbssAlign);
        // Symbols: live node symbols in original order with
        // remapped values, plus the TLS block marker (merge
        // validates and drops it). Dead symbols were shndx=0
        // in the in-place pass and merge skips those, so
        // omitting them here is byte-identical.
        for (size_t si = 0; si < obj.symbols.size(); ++si) {
            const auto& s = obj.symbols[si];
            if (s.name == "__aster_tls_block") {
                ParsedSymbol copy = s;
                if (obj.tlsIndex >= 0 &&
                    s.shndx == (uint16_t)obj.tlsIndex)
                    copy.size = out.tdata.size();
                else if (obj.tbssIndex >= 0 &&
                         s.shndx == (uint16_t)obj.tbssIndex)
                    copy.size = out.tbssSize;
                out.symbols.push_back(std::move(copy));
                continue;
            }
            const int64_t node = unit->nodeOfSym[si];
            if (node >= 0) {
                if (!isLive((size_t)node)) continue;
                ParsedSymbol copy = s;
                copy.value = newValue[(size_t)node];
                out.symbols.push_back(std::move(copy));
                continue;
            }
            // Non-node defined symbols the merge/init-order
            // scans could observe (section symbols and the
            // like) ride along unchanged, exactly as the
            // in-place pass left them; undefined symbols are
            // skipped by every consumer and stay out.
            if (s.shndx != 0 && !s.name.empty() &&
                ((s.info & 0xfu) != 2 || (s.info >> 4) == 1))
                out.symbols.push_back(s);
        }
    }
    pruneTimer.mark("gc-compact");
    return stats;
}
static GcStats pruneUnreachableFunctions(
        std::vector<ParsedObject>& objects,
        const std::vector<std::string>& entryRoots,
        const std::set<std::string>& weakNames = {}) {
    std::vector<std::shared_ptr<LinkUnit>> units;
    units.reserve(objects.size());
    for (auto& obj : objects)
        units.push_back(buildLinkUnit(std::move(obj)));
    std::vector<ParsedObject> compacted;
    GcStats stats =
        pruneLinkUnits(units, entryRoots, weakNames, compacted);
    objects = std::move(compacted);
    return stats;
}

// Applies R_AARCH64_CALL26 (283), R_AARCH64_ADR_PREL_PG_HI21 (275) and
// R_AARCH64_ADD_ABS_LO12_NC (277) relocations to an in-memory .text image.
// symbolKind: 0 = function in .text, 1 = object in .data, 2 = object in .bss,
//             3 = shared-object .got address slot. textVaddr is the link-time virtual address of text[0].
//
// `funcAddrDirect` (v0.23.24-dev): a static image may address a function
// directly — its text address is known at link time, and ADRP/ADD are
// PC-relative, so even a static PIE carries the right address wherever it
// loads. A shared object may not: its text cannot hold a load-time
// relocation, which is why the shared writers reroute every function
// address through a GOT slot before this point — there, an ADRP against a
// raw function symbol is a bug, and the check below catches it.
void resolveRelocations(std::vector<uint8_t>& text,const std::vector<LinkPending>& pending,
                        const std::map<std::string,uint64_t>& symbolVaddr,const std::map<std::string,int>& symbolKind,
                        uint64_t textVaddr,bool funcAddrDirect=false,uint64_t tlsVaddr=0,
                        const std::unordered_set<std::string_view>* directAddrOk=nullptr){
    for(const auto& r:pending){
        // v0.23.81-dev (audit ELF-P2-5 / S-01): the patch is an offset into
        // `text`, and every branch below reads (and, for TLS, writes) 4 or 8
        // bytes there. Upstream callers validate their offsets today
        // (parseObject's need=4/8 check, codegen's own layout), but this
        // function is the last place that can say no before the access, so
        // it checks instead of trusting the invariant: a TLS relocation
        // fills a MOVZ/MOVK pair (8 bytes), any other one instruction (4).
        const uint64_t need=(r.type==kRelTlsOff)?8u:4u;
        if(r.patch>text.size()||text.size()-r.patch<need)
            throw Error("relocation patch at offset "+std::to_string(r.patch)+" needs "+
                        std::to_string(need)+" bytes of .text and only "+
                        std::to_string(r.patch>text.size()?0:text.size()-r.patch)+
                        " remain for '"+r.symbol+"'");
        auto it=symbolVaddr.find(r.symbol);
        if(it==symbolVaddr.end()){
            if(r.type==283)throw Error("undefined function symbol '"+r.symbol+"'");
            throw Error("undefined global variable symbol '"+r.symbol+"'");
        }
        const int kind=symbolKind.at(r.symbol);
        // Adding a signed addend to an unsigned address must not wrap: a
        // wrapped target would sail past later bounds checks (ADD_LO12 only
        // examines the low 12 bits) and patch the wrong address.
        uint64_t target=it->second;
        if(r.addend>=0){
            if(target>UINT64_MAX-(uint64_t)r.addend)throw Error("relocation addend overflows the address of '"+r.symbol+"'");
            target+=(uint64_t)r.addend;
        }else{
            const uint64_t magnitude=(uint64_t)(-(r.addend+1))+1;   // safe for INT64_MIN
            if(target<magnitude)throw Error("relocation addend underflows the address of '"+r.symbol+"'");
            target-=magnitude;
        }
        uint32_t ins=0;for(int i=0;i<4;++i)ins|=uint32_t(text[(size_t)r.patch+i])<<(i*8);
        if(r.type==kRelTlsOff){
            // v0.23.51-dev: fill the TLS offset into the MOVZ/MOVK pair the
            // codegen emitted (lo16 then hi16, both in the immediate field
            // bits[20:5]). The symbol's vaddr is its absolute address
            // (tlsVaddr + offset); local-exec addresses a variable as
            // TPIDR_EL0 + offset, so the relocation carries the offset alone.
            // bits[20:5]); the access becomes TPIDR_EL0 + offset (local-exec).
            // v0.23.65-dev: the pair carries 32 bits (MOVZ lo16, MOVK hi16), and
            // an offset that does not fit used to be masked — `& 0xffffffffu`
            // — which silently aliased the variable onto another one 4 GiB
            // earlier in the block. Reachable: 513 thread-locals of 8 MiB each
            // is a 10 KB source, and the last one's offset is exactly 2^32. A
            // truncated address is worse than a refused program, so refuse.
            if(target<tlsVaddr)
                throw Error("thread-local symbol '"+r.symbol+"' resolves below the thread-local block");
            const uint64_t off=target-tlsVaddr;
            if(off>0xffffffffULL)
                throw Error("thread-local variable '"+r.symbol+"' sits at offset "+
                            std::to_string(off)+" in the thread-local block, which does not fit the "+
                            "32-bit MOVZ/MOVK pair a local-exec access carries (limit 4294967295)");
            const uint32_t val=uint32_t(off);
            uint32_t movz=0;for(int i=0;i<4;++i)movz|=uint32_t(text[(size_t)r.patch+i])<<(i*8);
            movz=(movz&~0x1fffe0u)|((val&0xffffu)<<5);
            for(int i=0;i<4;++i)text[(size_t)r.patch+i]=uint8_t(movz>>(i*8));
            uint32_t movk=0;for(int i=0;i<4;++i)movk|=uint32_t(text[(size_t)r.patch+4+i])<<(i*8);
            movk=(movk&~0x1fffe0u)|((val>>16)<<5);
            for(int i=0;i<4;++i)text[(size_t)r.patch+4+i]=uint8_t(movk>>(i*8));
            continue;
        }
        if(r.type==283){
            if(kind!=0)throw Error("CALL26 relocation references a non-function symbol '"+r.symbol+"'");
            int64_t delta=(int64_t)target-(int64_t)(textVaddr+r.patch);
            if((delta&3)!=0||delta<-(int64_t(1)<<27)||delta>=(int64_t(1)<<27))throw Error("AArch64 CALL26 relocation out of range for '"+r.symbol+"'");
            if((ins&0xfc000000u)!=0x94000000u)throw Error("CALL26 relocation does not point to a BL instruction");
            ins=(ins&0xfc000000u)|(uint32_t(delta>>2)&0x03ffffffu);
        } else if(r.type==275){
            if(kind==0&&!funcAddrDirect&&!(directAddrOk&&directAddrOk->count(r.symbol)))throw Error("global address relocation references a function symbol '"+r.symbol+"'");
            if((ins&0x9f000000u)!=0x90000000u)throw Error("ADRP relocation does not point to an ADRP instruction");
            const uint64_t p=textVaddr+r.patch;
            int64_t pageDelta=(int64_t)((target&~uint64_t(0xfff))-(p&~uint64_t(0xfff)))>>12;
            if(pageDelta<-(int64_t(1)<<20)||pageDelta>=(int64_t(1)<<20))throw Error("AArch64 ADRP relocation out of range for '"+r.symbol+"'");
            uint32_t immlo=uint32_t(pageDelta)&0x3u,immhi=(uint32_t(pageDelta)>>2)&0x7ffffu;
            ins=(ins&~((0x3u<<29)|(0x7ffffu<<5)))|(immlo<<29)|(immhi<<5);
        } else if(r.type==277) {
            if(kind==0&&!funcAddrDirect&&!(directAddrOk&&directAddrOk->count(r.symbol)))throw Error("global address relocation references a function symbol '"+r.symbol+"'");
            if((ins&0xff800000u)!=0x91000000u)throw Error("low-12 relocation does not point to an ADD immediate instruction");
            ins=(ins&~(0xfffu<<10))|(uint32_t(target&0xfffu)<<10);
        } else {
            throw Error("unsupported relocation type "+std::to_string(r.type)+" for '"+r.symbol+"'");
        }
        for(int i=0;i<4;++i)text[(size_t)r.patch+i]=uint8_t(ins>>(i*8));
    }
}

#pragma pack(push,1)
struct Elf64Dyn { int64_t tag; uint64_t val; };
#pragma pack(pop)

// Emit an ELF64 AArch64 shared object (ET_DYN) that Linux/glibc can dlopen.
//
// Link-time virtual addresses equal file offsets (base 0); the dynamic loader adds the load bias
// to every virtual address, so no instruction in .text depends on where the object lands.
//   segment 0 (R+X, offset 0, vaddr 0): ELF header, program headers, .text, .dynsym, .dynstr,
//                                       .hash, .rela.dyn
//   segment 1 (R+W): .data, .got, .dynamic, .bss
// .got holds one 8-byte address slot per defined global. Shared-object code reaches a global
// through its slot, and the slot contents are fixed up at load time by R_AARCH64_RELATIVE
// entries in .rela.dyn (addend = the global's link-time address), so the relocation is load
// bearing: a loader that skipped it would hand the code a wrong address.
void writeSharedObject(const std::string& path,std::vector<uint8_t>& text,
                       const std::vector<LinkPending>& pending,const std::vector<SoExport>& exports,
                       const std::vector<uint8_t>& data,uint64_t bssSize,
                       const std::vector<ObjectLayout::GlobalDef>& globalsIn,int64_t initOffset,
                       const DebugLineBlob& debugLine,
                       const DebugInfoBlob& debugInfo,
                       const std::vector<uint8_t>& ehFrame,
                       const std::vector<EhFrameBlob::Patch>& ehFramePatches,
                       const std::vector<std::pair<std::string,uint64_t>>& ehFrameFdes,
                       // v0.23.52-dev: the thread-local block. `tls` is the .tdata
                       // bytes (may be empty when every thread-local is
                       // zero-initialized); `tbssSize` is the .tbss tail, which
                       // owns no file bytes at all. The per-variable block offsets
                       // travel inside `globalsIn` as kind 4 (.tdata) and kind 5
                       // (.tbss), the same ObjectLayout entries the object writer
                       // emits, so nothing here has to recompute an offset.
                       const std::vector<uint8_t>& tls,uint64_t tbssSize,
                       // v0.23.54-dev: page size for the loadable segments (see writeElfBytes
                       // for the Android 16 KB reasoning). Default 4096 keeps bytes identical.
                       uint64_t pageSize,
                       // v0.23.79-dev (D-05): the SysV writer used to hardcode
                       // kTlsBlockAlign everywhere; it now receives the block's
                       // real alignment, exactly as the Dyn writer does.
                       uint64_t tlsAlign,
                       const std::vector<DataReloc>& dataRelocs){
    enum { S_NULL=0,S_TEXT=1,S_DYNSYM=2,S_DYNSTR=3,S_HASH=4,S_RELA=5,S_DATA=6,S_GOT=7,S_DYNAMIC=8,S_BSS=9,S_INIT_ARRAY=10,S_SYMTAB=11,S_STRTAB=12,S_SHSTR=13,S_NUM=14 };
    const bool hasInit=initOffset>=0;
    const bool hasDebugLine=!debugLine.bytes.empty();
    // v0.23.32-dev: the same two sections the gnu-hash path emits, laid out the
    // same way — after everything else, so no existing index or offset moves.
    const bool hasDebugInfo=!debugInfo.bytes.empty();
    const bool hasEhFrame=!ehFrame.empty();
    if(text.empty())throw Error("cannot write a shared object without code");
    if(exports.empty())throw Error("shared object must export at least one function");
    // v0.23.52-dev: split the incoming globals into the ordinary ones and the
    // thread-local ones. A thread-local must not get a .dynsym entry, a RELATIVE
    // GOT slot or a place in .data/.bss — it is addressed through a
    // global-dynamic descriptor pair — so it is taken out of the list before anything
    // below counts or indexes it. Doing the split here rather than at the call
    // site means a caller cannot forget it.
    std::vector<ObjectLayout::GlobalDef> globals;
    std::vector<ObjectLayout::GlobalDef> tlsGlobals;
    for(const auto& g:globalsIn){ if(g.kind==4||g.kind==5) tlsGlobals.push_back(g); else globals.push_back(g); }
    const size_t nglobals=globals.size(),nTls=tlsGlobals.size();
    // v0.23.81-dev (ELF-P2-1): the Dyn writer learned in H-2 that a defined
    // function's address is a RELATIVE GOT slot, but this writer never did:
    // a callback-table-only .so (no imports, no --soname, no --needed, no
    // rodata) takes this path and died with "undefined global variable
    // symbol '__aster_gat_cb_add'". Derive the address-taken functions from
    // the pending GAT relocations — the only place this writer can see them
    // — and give each one a GOT slot exactly as the Dyn writer does. A TLS
    // slot (`__aster_gat___aster_tls_<name>`) strips to a global, never an
    // export, so it cannot land here by mistake. With no such function every
    // formula below is identical to before, so existing outputs are byte
    // identical.
    std::vector<std::string> funcAddrRefs;
    {
        std::set<std::string> exportNames;
        for(const auto& e:exports)exportNames.insert(e.name);
        std::set<std::string> seen;
        for(const auto& r:pending){
            if(r.symbol.compare(0,12,"__aster_gat_")!=0)continue;
            std::string base=r.symbol.substr(12);
            if(base.compare(0,12,"__aster_tls_")==0)base=base.substr(12);
            if(exportNames.count(base)&&seen.insert(base).second)funcAddrRefs.push_back(base);
        }
    }
    const size_t nFuncAddr=funcAddrRefs.size();
    const bool hasTdata=!tls.empty(),hasTbss=tbssSize>0,hasTls=hasTdata||hasTbss||nTls>0;
    // .dynstr / .dynsym: index 0 is the reserved null symbol, then one GLOBAL FUNC per export.
    std::string dynstr(1,'\0');
    std::vector<uint32_t> nameOff(exports.size());
    for(size_t i=0;i<exports.size();++i){nameOff[i]=(uint32_t)dynstr.size();dynstr+=exports[i].name;dynstr.push_back('\0');}
    // Thread-locals get defined STT_TLS .dynsym entries after the exports,
    // named as GNU ld names them (mangled only on a name collision): the
    // TLSDESC descriptor relocation must reference the TLS symbol itself
    // (P5 greeting rounds 1-3: initial-exec refused by bionic dlopen,
    // trad global-dynamic returned a small integer on device).
    std::vector<uint32_t> tlsNameOff(nTls);
    {
        std::set<std::string> taken;
        for(const auto& e:exports)taken.insert(e.name);
        for(const auto& g:globals)taken.insert(g.name);
        for(size_t i=0;i<nTls;++i){
            std::string name=tlsGlobals[i].name;
            if(taken.count(name))name="__aster_tls_"+name;
            while(taken.count(name))name+="_";
            taken.insert(name);
            tlsNameOff[i]=(uint32_t)dynstr.size();dynstr+=name;dynstr.push_back('\0');
        }
    }
    // v0.23.51-dev: symbol-versioning string pool. The default version name and the
    // libc version requirement live in .dynstr so VERDEF/VERNEED can name them.
    auto addVerStr=[&](const std::string& s)->uint32_t{uint32_t o=(uint32_t)dynstr.size();dynstr+=s;dynstr.push_back('\0');return o;};
    // v0.23.51-dev: the BASE version name. ld names a library's BASE verdef after its
    // soname; this writer emits no DT_SONAME, so — exactly as ld does for `gcc -shared`
    // without `-soname` (checked against the linker: the BASE name is the output file's
    // basename) — the output file's basename plays that role.
    std::string baseName=path;
    if(size_t slash=baseName.find_last_of('/');slash!=std::string::npos)baseName=baseName.substr(slash+1);
    const uint32_t verBaseStr=addVerStr(baseName);
    const uint32_t verAsterStr=addVerStr("aster");
    const uint32_t verLibcStr=addVerStr("libc.so.6");
    const uint32_t verGlibcStr=addVerStr("GLIBC_2.17");
    auto elfHash=[&](const char* q)->uint32_t{uint32_t h=0,g;for(;*q;++q){h=(h<<4)+((uint32_t)(unsigned char)*q);if((g=h&0xf0000000u))h^=g>>24;h&=~g;}return h;};
    std::vector<Sym> dynsym(1+exports.size()+nTls);
    for(size_t i=0;i<exports.size();++i){Sym& s=dynsym[i+1];s.name=nameOff[i];s.info=0x12;s.other=0;s.shndx=S_TEXT;s.value=exports[i].offset;s.size=exports[i].size;}
    // shndx is filled once the .tdata/.tbss section indices are known
    // (below); st_value is the block offset, as GNU ld emits for STT_TLS.
    for(size_t i=0;i<nTls;++i){Sym& s=dynsym[1+exports.size()+i];s.name=tlsNameOff[i];s.info=0x16;s.other=0;s.shndx=0;s.value=tlsGlobals[i].offset;s.size=tlsGlobals[i].size;}
    // v0.23.51-dev: .gnu.version — one 16-bit version index per .dynsym entry. The null
    // symbol is VER_NDX_LOCAL (0); every exported symbol belongs to the default "aster"
    // version (index 2). A shared object written here has no undefined imports, so no
    // symbol needs the libc VERNEED (index 3). Index 1 is reserved for the BASE verdef:
    // glibc's _dl_check_map_versions (elf/dl-version.c) skips entries with
    // VER_FLG_BASE, so l_versions[1] stays zeroed and _dl_fixup reads versym 1 as
    // "no version" — an import left at index 1 therefore binds whatever default
    // version the defining object offers (libc's for a C symbol, "aster" for another
    // Aster .so).
    std::vector<uint8_t> gnuVersion(dynsym.size()*2,0);
    for(size_t i=1;i<dynsym.size();++i)gnuVersion[i*2]=2;
    // .hash: DT_HASH / SysV hash table so the loader can resolve the exported names.
    const uint32_t nchain=(uint32_t)dynsym.size();
    const uint32_t nbucket=nchain<3?3:nchain;
    std::vector<uint32_t> hash(2+size_t(nbucket)+size_t(nchain),0u);
    hash[0]=nbucket;hash[1]=nchain;
    uint32_t* buckets=hash.data()+2;uint32_t* chains=buckets+nbucket;
    for(uint32_t i=1;i<nchain;++i){const char* n=dynstr.c_str()+dynsym[i].name;unsigned long hsh=0,g;
        for(const char* q=n;*q;++q){hsh=(hsh<<4)+((unsigned char)*q);if((g=hsh&0xf0000000ul))hsh^=g>>24;hsh&=~g;}
        const uint32_t b=uint32_t(hsh%nbucket);chains[i]=buckets[b];buckets[b]=i;}
    // Section / segment layout. Only the two PT_LOAD boundaries are page aligned.
    const uint64_t textOff=pageSize,textEnd=textOff+text.size();
    const uint64_t dynsymOff=alignUp(textEnd,8),dynsymSize=uint64_t(dynsym.size())*sizeof(Sym);
    const uint64_t dynstrOff=dynsymOff+dynsymSize,dynstrSize=dynstr.size();
    const uint64_t hashOff=alignUp(dynstrOff+dynstrSize,4),hashSize=uint64_t(hash.size())*4;
    // P5 device rounds 1-3: + one TLSDESC descriptor relocation per
    // thread-local. They go at the end of the table, never before the
    // RELATIVE block, because DT_RELACOUNT below counts the run of
    // RELATIVE entries the loader may skip in one go -- interleaving a
    // descriptor relocation would make that count a lie.
    const uint64_t relaOff=alignUp(hashOff+hashSize,8),relaSize=uint64_t(nglobals+nFuncAddr+nTls+(hasInit?1u:0u)+dataRelocs.size())*sizeof(Rela);
    uint64_t seg0End=relaOff+relaSize;
    // v0.23.51-dev: place the three GNU version sections right after .rela.dyn, inside the
    // read-only PT_LOAD, so no existing offset or vaddr moves. .gnu.version is one 2-byte
    // index per .dynsym entry; .gnu.version_d holds the BASE and the default "aster"
    // VERDEFs; .gnu.version_r holds the libc.so.6 / GLIBC_2.17 VERNEED.
    const uint64_t gnuVersionOff=seg0End,gnuVersionSize=gnuVersion.size();
    const uint64_t verDefOff=alignUp(gnuVersionOff+gnuVersionSize,8);
    const uint64_t verDefSize=56;                                    // two (Elf64_Verdef(20) + Elf64_Verdaux(8)) records
    const uint64_t verNeedOff=alignUp(verDefOff+verDefSize,8);
    const uint64_t verNeedSize=32;                                   // Elf64_Verneed(16) + Elf64_Vernaux(16)
    seg0End=verNeedOff+verNeedSize;
    const uint64_t dataVaddr=alignUp(seg0End,pageSize),dataSize=data.size();
    // Keep user .data writable, but put init_array/GOT/.dynamic on dedicated pages so
    // PT_GNU_RELRO can protect them without accidentally making ordinary globals read-only.
    const uint64_t relroVaddr=alignUp(dataVaddr+dataSize,pageSize);
    const uint64_t initArrVaddr=relroVaddr,initArrSize=hasInit?8:0;
    // P5 device rounds 1-3: one 16-byte TLSDESC descriptor pair per
    // thread-local, after every ordinary GOT slot, so no existing slot
    // moves. The loader fills {resolver, arg}.
    const uint64_t gotVaddr=initArrVaddr+initArrSize,gotSize=uint64_t(nglobals+nFuncAddr+2*nTls)*8;
    const uint32_t kDynEntries=15u+(hasInit?2u:0u); // nine tags + five version tags + DT_NULL (DT_INIT_ARRAY adds two)
    const uint64_t dynOff=alignUp(gotVaddr+gotSize,8),dynSize=uint64_t(kDynEntries)*sizeof(Elf64Dyn);
    const uint64_t seg1End=dynOff+dynSize;
    const uint64_t relroEnd=alignUp(seg1End,pageSize);
    // v0.23.52-dev: the thread-local block is outside RELRO because .tdata is
    // SHF_WRITE — it is the initializer template for one thread's copy, and a
    // running thread writes its own. It goes directly after the RELRO page,
    // before .bss, so the writable PT_LOAD's file size stops at .tdata instead
    // of spanning a zero-filled .bss. Order: RELRO | .tdata | .tbss | .bss.
    const uint64_t tdataVaddr=hasTls?alignUp(relroEnd,tlsAlign):0,tdataSize=tls.size();
    const uint64_t tbssVaddr=hasTls?alignUp(tdataVaddr+tdataSize,tlsAlign):0;
    const uint64_t tlsMemEnd=hasTbss?tbssVaddr+tbssSize:(hasTls?tdataVaddr+tdataSize:relroEnd);
    const uint64_t bssVaddr=hasTls?alignUp(tlsMemEnd,8):relroEnd;
    const uint64_t bssMemEnd=bssVaddr+bssSize;
    const uint64_t dataMemEnd=hasTls?(bssSize>0?bssMemEnd:tlsMemEnd):bssMemEnd;
    const uint64_t textVaddr=textOff;
    // .dynsym values are virtual addresses, not .text-relative offsets.
    for(size_t i=0;i<exports.size();++i)dynsym[i+1].value=textVaddr+exports[i].offset;
    // .got slots and their R_AARCH64_RELATIVE relocations (addend = the global's link-time address).
    std::vector<uint8_t> got((size_t)gotSize,0);
    std::vector<Rela> relas(nglobals+nFuncAddr+nTls+(hasInit?1u:0u)+dataRelocs.size());
    std::vector<uint8_t> dataBytes=data;
    std::map<std::string,uint64_t> symbolVaddr;std::map<std::string,int> symbolKind;
    for(size_t i=0;i<nglobals;++i){
        const uint64_t v=globals[i].kind==1?dataVaddr+globals[i].offset:bssVaddr+globals[i].offset;
        for(int k=0;k<8;++k)got[i*8+k]=uint8_t(v>>(k*8));
        relas[i].offset=gotVaddr+uint64_t(i)*8;relas[i].info=1027;relas[i].addend=(int64_t)v;
        const std::string slot=gatSymbol(globals[i].name);
        symbolVaddr[slot]=gotVaddr+uint64_t(i)*8;symbolKind[slot]=3;
    }
    // v0.23.81-dev (ELF-P2-1): the RELATIVE GOT slots for defined functions
    // whose address is taken, after the globals and before the init entry, so
    // the RELATIVE run DT_RELACOUNT counts stays unbroken.
    if(nFuncAddr>0){
        std::map<std::string,uint64_t> exportVaddr;
        for(const auto& e:exports)exportVaddr[e.name]=textVaddr+e.offset;
        for(size_t i=0;i<nFuncAddr;++i){
            const uint64_t v=exportVaddr.at(funcAddrRefs[i]);
            const uint64_t slot=gotVaddr+uint64_t(nglobals+i)*8;
            for(int k=0;k<8;++k)got[(nglobals+i)*8+k]=uint8_t(v>>(k*8));
            Rela& r=relas[nglobals+i];r.offset=slot;r.info=1027;r.addend=(int64_t)v;
            symbolVaddr[gatSymbol(funcAddrRefs[i])]=slot;symbolKind[gatSymbol(funcAddrRefs[i])]=3;
        }
    }
    if(hasInit){Rela& r=relas[nglobals+nFuncAddr];r.offset=initArrVaddr;r.info=1027;r.addend=(int64_t)(textVaddr+uint64_t(initOffset));}
    // P5c: address-valued .data fields (defined symbols only here;
    // this writer has no imports, and rodata targets take the Dyn
    // path). RELATIVE entries, inside the DT_RELACOUNT run.
    {
        std::map<std::string,uint64_t> definedVaddr;
        for(const auto& e:exports)definedVaddr[e.name]=textVaddr+e.offset;
        for(const auto& g:globals)
            definedVaddr[g.name]=(g.kind==1?dataVaddr:bssVaddr)+g.offset;
        for(size_t i=0;i<dataRelocs.size();++i){
            const auto& dr=dataRelocs[i];
            auto it=definedVaddr.find(dr.symbol);
            if(it==definedVaddr.end())
                throw Error("data relocation references undefined symbol '"+dr.symbol+"'");
            if(dr.offset>dataBytes.size()||dataBytes.size()-dr.offset<8)
                throw Error("internal error: data relocation out of bounds for '"+dr.symbol+"'");
            const uint64_t v=it->second+(uint64_t)dr.addend;
            for(int k=0;k<8;++k)dataBytes[(size_t)dr.offset+k]=uint8_t(v>>(k*8));
            Rela& r=relas[nglobals+nFuncAddr+(hasInit?1u:0u)+i];
            r.offset=dataVaddr+dr.offset;r.info=1027;r.addend=(int64_t)v;
        }
    }
    // P5 device rounds 1-3: the thread-local TLSDESC descriptor pairs,
    // one R_AARCH64_TLSDESC relocation each referencing the variable's
    // defined STT_TLS dynsym entry with addend 0 -- the form NDK clang
    // emits for arm64 (st_value carries the block offset). The pair is
    // left zeroed in the file, as ld leaves it; the loader fills both
    // words. This replaced first the initial-exec TPREL64 slot bionic
    // dlopen refuses, then the trad global-dynamic descriptor pair
    // whose __tls_get_addr returned a small integer on device.
    for(size_t i=0;i<nTls;++i){
        const uint64_t slot=gotVaddr+(nglobals+nFuncAddr+2*i)*8;
        const uint64_t tlsSymIdx=1+exports.size()+i;
        Rela& rm=relas[nglobals+nFuncAddr+(hasInit?1u:0u)+dataRelocs.size()+i];
        rm.offset=slot;rm.info=(tlsSymIdx<<32)|kRelTlsDesc;rm.addend=0;
        symbolVaddr[gatTlsSymbol(tlsGlobals[i].name)]=slot;symbolKind[gatTlsSymbol(tlsGlobals[i].name)]=3;
    }
    for(const auto& e:exports){symbolVaddr[e.name]=textVaddr+e.offset;symbolKind[e.name]=0;}
    resolveRelocations(text,pending,symbolVaddr,symbolKind,textVaddr);
    // v0.23.51-dev: the two version tables. .gnu.version_d declares the BASE version
    // (VER_FLG_BASE, hash 0 — glibc deliberately drops it from l_versions, which is
    // what makes versym 1 mean "unversioned") followed by the default "aster" version;
    // .gnu.version_r declares this object's need for libc.so.6 at GLIBC_2.17.
    // Structures are the little-endian ELF64 Verdef/Verdaux and Verneed/Vernaux
    // layouts; the version names are SysV-hashed into vd_hash/vna_hash. This is the
    // exact shape ld emits (checked against gcc): BASE@1 + named@2 + verneed aux@3.
    std::vector<uint8_t> verDef(verDefSize,0),verNeed(verNeedSize,0);
    auto pv32=[&](std::vector<uint8_t>& v,size_t o,uint32_t x){for(int k=0;k<4;++k)v[o+(size_t)k]=uint8_t(x>>(8*k));};
    auto pv16=[&](std::vector<uint8_t>& v,size_t o,uint32_t x){v[o]=uint8_t(x);v[o+1]=uint8_t(x>>8);};
    pv16(verDef,0,1);            // vd_version = 1
    pv16(verDef,2,1);            // vd_flags = VER_FLG_BASE
    pv16(verDef,4,1);            // vd_ndx = 1 (the BASE version index)
    pv16(verDef,6,1);            // vd_cnt = 1 (one auxiliary string)
    pv32(verDef,8,0);            // vd_hash = 0 (BASE versions hash to nothing)
    pv32(verDef,12,20);          // vd_aux = offset to Verdaux (right after Verdef)
    pv32(verDef,16,28);          // vd_next = 28 (the "aster" Verdef follows)
    pv32(verDef,20,verBaseStr);  // vda_name -> the library's BASE name
    pv32(verDef,24,0);           // vda_next = 0
    pv16(verDef,28,1);           // vd_version = 1
    pv16(verDef,30,0);           // vd_flags = 0
    pv16(verDef,32,2);           // vd_ndx = 2 (the default version index)
    pv16(verDef,34,1);           // vd_cnt = 1 (one auxiliary string)
    pv32(verDef,36,elfHash("aster"));  // vd_hash
    pv32(verDef,40,20);          // vd_aux = offset to Verdaux (right after Verdef)
    pv32(verDef,44,0);           // vd_next = 0 (last Verdef)
    pv32(verDef,48,verAsterStr); // vda_name -> "aster"
    pv32(verDef,52,0);           // vda_next = 0
    pv16(verNeed,0,1);           // vn_version = 1
    pv16(verNeed,2,1);           // vn_cnt = 1 (one auxiliary entry)
    pv32(verNeed,4,verLibcStr);  // vn_file -> "libc.so.6"
    pv32(verNeed,8,16);          // vn_aux = offset to Vernaux (right after Verneed)
    pv32(verNeed,12,0);          // vn_next = 0 (only one Verneed)
    pv32(verNeed,16,elfHash("GLIBC_2.17"));  // vna_hash
    pv16(verNeed,20,0);          // vna_flags = 0
    pv16(verNeed,22,3);          // vna_other = 3 (the VERNEED version index)
    pv32(verNeed,24,verGlibcStr);  // vna_name -> "GLIBC_2.17"
    pv16(verNeed,28,0);          // vna_next = 0
    // .dynamic
    std::vector<Elf64Dyn> dyn;
    dyn.push_back({4,(uint64_t)hashOff});              // DT_HASH
    dyn.push_back({5,(uint64_t)dynstrOff});            // DT_STRTAB
    dyn.push_back({6,(uint64_t)dynsymOff});            // DT_SYMTAB
    dyn.push_back({10,(uint64_t)dynstrSize});          // DT_STRSZ
    dyn.push_back({11,sizeof(Sym)});                   // DT_SYMENT
    dyn.push_back({7,(uint64_t)relaOff});              // DT_RELA
    dyn.push_back({8,(uint64_t)relaSize});             // DT_RELASZ
    dyn.push_back({9,sizeof(Rela)});                   // DT_RELAENT
    if(hasInit){dyn.push_back({25,(uint64_t)initArrVaddr});dyn.push_back({27,(uint64_t)initArrSize});} // DT_INIT_ARRAY / DT_INIT_ARRAYSZ
    dyn.push_back({1879048185,(uint64_t)(nglobals+nFuncAddr+(hasInit?1u:0u)+dataRelocs.size())});    // DT_RELACOUNT
    dyn.push_back({0x6ffffffc,(uint64_t)verDefOff});   // DT_VERDEF -> .gnu.version_d
    dyn.push_back({0x6ffffffd,2});                     // DT_VERDEFNUM (BASE + "aster")
    // v0.23.77-dev (audit A-16): this writer (SysV hash, no imports) has no
    // DT_NEEDED at all, so it cannot honour a VERNEED either. The section is
    // still emitted — its layout predates this round and removing it would move
    // every offset after it — but DT_VERNEED/DT_VERNEEDNUM are not registered:
    // loaders check VERNEED files against DT_NEEDED before mapping anything, and
    // Android's bionic refuses a library whose VERNEED names libc.so.6 while
    // DT_NEEDED does not ("cannot find \"libc.so.6\" from verneed[0]"). glibc
    // only tolerates it because libc is loaded anyway.
    dyn.push_back({0x6ffffff0,(uint64_t)gnuVersionOff}); // DT_VERSYM -> .gnu.version
    dyn.push_back({0,0});                              // DT_NULL
    // v0.23.77-dev (audit A-16 follow-up): the section is laid out for
    // kDynEntries slots so every later offset stays put, but A-16 stopped
    // registering DT_VERNEED/DT_VERNEEDNUM and left the vector two entries
    // short. writeSharedObject() then wrote dynSize bytes from that shorter
    // vector, reading 32 bytes past the heap allocation: an ASLR pointer and
    // string fragments landed in .dynamic, so two identical build-so runs
    // produced different hashes and no frozen baseline could ever reproduce.
    // Pad with DT_NULL — loaders stop at the first one, so extra ones are
    // legal — to make the bytes deterministic without moving a single offset.
    // Guard the other direction too: a future tag must not silently overrun
    // the reserved layout again.
    if(dyn.size()>kDynEntries)throw Error("internal error: .dynamic needs more slots than its reserved layout");
    dyn.resize(kDynEntries,Elf64Dyn{0,0});
    // Section headers (the string table and the header table itself are not loaded).
    std::string shstr(1,'\0');
    auto addShName=[&](const char* n){uint32_t o=(uint32_t)shstr.size();shstr+=n;shstr.push_back('\0');return o;};
    const uint32_t nText=addShName(".text"),nDynsym=addShName(".dynsym"),nDynstr=addShName(".dynstr"),nHash=addShName(".hash"),
                   nRela=addShName(".rela.dyn"),nData=addShName(".data"),nGot=addShName(".got"),nDynamic=addShName(".dynamic"),
                   nBss=addShName(".bss");
    const uint32_t nInitArray=hasInit?addShName(".init_array"):0;
    const uint32_t nGnuVersion=addShName(".gnu.version"),nGnuVersionD=addShName(".gnu.version_d"),nGnuVersionR=addShName(".gnu.version_r");
    // v0.23.52-dev: the thread-local sections. Named last so no other name offset
    // moves when they are absent.
    const uint32_t nTdata=hasTdata?addShName(".tdata"):0,nTbss=hasTbss?addShName(".tbss"):0;
    const uint32_t nSymtab=addShName(".symtab"),nStrtab=addShName(".strtab"),nShstr=addShName(".shstrtab");
    const uint32_t nDebugLine=hasDebugLine?addShName(".debug_line"):0;
    const uint32_t nDebugAbbrev=hasDebugInfo?addShName(".debug_abbrev"):0;
    const uint32_t nDebugInfo=hasDebugInfo?addShName(".debug_info"):0;
    const uint32_t nEhFrame=hasEhFrame?addShName(".eh_frame"):0;
    const uint32_t nEhFrameHdr=hasEhFrame?addShName(".eh_frame_hdr"):0;
    const int kSymIdx=hasInit?S_SYMTAB:(S_SYMTAB-1);
    const int kStrIdx=hasInit?S_STRTAB:(S_STRTAB-1);
    const int kShstrIdx=hasInit?S_SHSTR:(S_SHSTR-1);
    const int kShnum=hasInit?S_NUM:(S_NUM-1);
    // .debug_line goes after every other section, including the string tables,
    // so that no existing index or offset moves: only shnum grows. v0.23.32-dev
    // puts .debug_abbrev and .debug_info after it, for the same reason.
    const int kDlIdx=hasDebugLine?kShnum:0;
    const int kDaIdx=kShnum+(hasDebugLine?1:0),kDiIdx=kDaIdx+1;
    // v0.23.33-dev: .eh_frame and .eh_frame_hdr go last, and they are the first
    // sections here that a running program reads — so unlike the debug sections
    // they ride in a PT_LOAD of their own.
    const int kEfIdx=kDiIdx+1,kEfhIdx=kDiIdx+2;
    // v0.23.52-dev: .tdata and .tbss take the two slots just before the three GNU
    // version sections. They are numbered from the end backwards for the same
    // reason everything else here is: the sections that already existed keep the
    // indices they had, and only shnum grows.
    const int nTlsSec=(hasTdata?1:0)+(hasTbss?1:0);
    const int kShnumAll=kShnum+(hasDebugLine?1:0)+(hasDebugInfo?2:0)+(hasEhFrame?2:0)+3+nTlsSec;
    const int kVerBase=kShnumAll-3;
    const int kTdataIdx=kVerBase-nTlsSec,kTbssIdx=hasTdata?kTdataIdx+1:kTdataIdx;
    for(size_t i=0;i<nTls;++i)
        dynsym[1+exports.size()+i].shndx=(uint16_t)(tlsGlobals[i].kind==4?(hasTdata?kTdataIdx:kTbssIdx):(hasTbss?kTbssIdx:kTdataIdx));
    // Source-level symbols: every exported function and every defined global/array. Synthetic
    // internal routines (__aster_init*) are already in .dynsym but are not source-level names.
    std::vector<OutSym> outSymbols;outSymbols.reserve(exports.size()+nglobals);
    for(const auto& e:exports){if(e.name.compare(0,8,"__aster_")==0)continue;outSymbols.push_back({e.name,0,e.offset,e.size});}
    for(size_t i=0;i<nglobals;++i)outSymbols.push_back({globals[i].name,globals[i].kind==1?1:2,globals[i].offset,globals[i].size});
    const SymTable st=buildSymbolTable(outSymbols,textVaddr,dataVaddr,bssVaddr,S_TEXT,S_DATA,S_BSS);
    // .symtab/.strtab and the section-header table are appended past the end of the loaded
    // segments, so no PT_LOAD boundary, no tag and no loaded byte changes.
    // v0.23.52-dev: "past the end of the loaded segments" now includes .tdata,
    // which is the last thing in the writable PT_LOAD that has file bytes.
    const uint64_t symOff=alignUp(hasTdata?tdataVaddr+tdataSize:relroEnd,8),symSize=uint64_t(st.syms.size())*sizeof(Sym);
    const uint64_t strOff=symOff+symSize,shstrOff=strOff+st.strtab.size();
    const uint64_t shoff=alignUp(shstrOff+shstr.size(),8);
    // The line program is laid out past the section-header table, so nothing
    // that is already placed has to move.
    const uint64_t afterShdr=alignUp(shoff+uint64_t(kShnumAll)*sizeof(Shdr),8);
    const uint64_t debugLineOff=hasDebugLine?afterShdr:0;
    std::vector<uint8_t> debugLineBytes=debugLine.bytes;
    for(uint64_t site:debugLine.patchSites)dbgPatchAddress(debugLineBytes,site,textVaddr);
    // Every address the unit wrote as a zero is filled in here, against the one
    // thing that knows where each symbol ended up: the layout above.
    const uint64_t afterDebugLine=hasDebugLine?debugLineOff+debugLine.bytes.size():afterShdr;
    const uint64_t debugAbbrevOff=hasDebugInfo?afterDebugLine:0;
    const uint64_t debugInfoOff=hasDebugInfo?alignUp(debugAbbrevOff+debugInfo.abbrev.size(),8):0;
    std::vector<uint8_t> debugInfoBytes=debugInfo.bytes;
    if(hasDebugInfo){
        std::map<std::string,uint64_t> symVaddr;
        symVaddr[".text"]=textVaddr;
        for(const auto& e:exports)symVaddr[e.name]=textVaddr+e.offset;
        for(const auto& g:globals)symVaddr[g.name]=(g.kind==1?dataVaddr:bssVaddr)+g.offset;
        for(const auto& p:debugInfo.patches){
            auto it=symVaddr.find(p.symbol);
            if(it==symVaddr.end())throw Error("internal error: .debug_info references a symbol the shared object does not define: "+p.symbol);
            dbgPatchAddress(debugInfoBytes,p.offset,it->second+(uint64_t)p.addend);
        }
    }
    // v0.23.33-dev: .eh_frame, resolved the same way, and the header an
    // unwinder searches — one sorted row per FDE, every column a displacement
    // from the header itself, so a loaded object at any address can read them.
    const uint64_t afterDebugInfo=hasDebugInfo?debugInfoOff+debugInfoBytes.size():afterDebugLine;
    const uint64_t ehFrameOff=hasEhFrame?alignUp(afterDebugInfo,8):0;
    const uint64_t ehFrameHdrOff=hasEhFrame?alignUp(ehFrameOff+ehFrame.size(),8):0;
    std::vector<uint8_t> ehFrameBytes=ehFrame,ehFrameHdr;
    if(hasEhFrame){
        std::map<std::string,uint64_t> symVaddr;
        symVaddr[".text"]=textVaddr;
        for(const auto& e:exports)symVaddr[e.name]=textVaddr+e.offset;
        for(const auto& g:globals)symVaddr[g.name]=(g.kind==1?dataVaddr:bssVaddr)+g.offset;
        for(const auto& p:ehFramePatches){
            auto it=symVaddr.find(p.symbol);
            if(it==symVaddr.end())throw Error("internal error: .eh_frame references a symbol the shared object does not define: "+p.symbol);
            if(p.offset+4>ehFrameBytes.size())throw Error("internal error: .eh_frame address patch is out of bounds");
            const int64_t disp=(int64_t)(it->second+(uint64_t)p.addend)-(int64_t)(ehFrameOff+p.offset);
            if(disp<-2147483648ll||disp>2147483647ll)throw Error("internal error: .eh_frame displacement does not fit in 32 bits");
            for(int i=0;i<4;++i)ehFrameBytes[(size_t)p.offset+(size_t)i]=uint8_t((uint32_t)disp>>(8*i));
        }
        std::vector<std::pair<uint64_t,uint64_t>> table;
        for(const auto& f:ehFrameFdes){auto it=symVaddr.find(f.first);if(it!=symVaddr.end())table.push_back({it->second,f.second});}
        std::sort(table.begin(),table.end());
        ehFrameHdr.push_back(1);                       // version
        ehFrameHdr.push_back(0x1b);                    // eh_frame_ptr: pcrel sdata4
        ehFrameHdr.push_back(0x03);                    // fde_count: udata4
        ehFrameHdr.push_back(0x3b);                    // table: datarel sdata4
        ehPut32(ehFrameHdr,(uint32_t)((int64_t)ehFrameOff-(int64_t)(ehFrameHdrOff+4)));
        ehPut32(ehFrameHdr,(uint32_t)table.size());
        for(const auto& e:table){
            ehPut32(ehFrameHdr,(uint32_t)((int64_t)e.first-(int64_t)ehFrameHdrOff));
            ehPut32(ehFrameHdr,(uint32_t)((int64_t)(ehFrameOff+e.second)-(int64_t)ehFrameHdrOff));
        }
    }
    std::vector<Shdr> sh(kShnumAll);
    auto setSh=[&](int i,uint32_t name,uint32_t type,uint64_t flags,uint64_t addr,uint64_t off,uint64_t size,uint32_t link,uint32_t info,uint64_t align,uint64_t entsize){
        Shdr& e=sh[i];e.name=name;e.type=type;e.flags=flags;e.addr=addr;e.offset=off;e.size=size;e.link=link;e.info=info;e.addralign=align;e.entsize=entsize;};
    setSh(S_TEXT,nText,1,0x6,textVaddr,textOff,text.size(),0,0,4,0);
    setSh(S_DYNSYM,nDynsym,11,0x2,dynsymOff,dynsymOff,dynsymSize,S_DYNSTR,1,8,sizeof(Sym));
    setSh(S_DYNSTR,nDynstr,3,0x2,dynstrOff,dynstrOff,dynstrSize,0,0,1,0);
    // v0.23.66-dev: entsize 4, not 0. A SysV hash table is an array of 32-bit
    // words (nbucket, nchain, then that many buckets and chains); GNU ld's
    // readelf prints "04" in the ES column for .hash and Aster printed "00",
    // which makes the table look like it has no entries to a reader that
    // divides sh_size by sh_entsize.
    setSh(S_HASH,nHash,5,0x2,hashOff,hashOff,hashSize,S_DYNSYM,0,4,4);
    setSh(S_RELA,nRela,4,0x2,relaOff,relaOff,relaSize,S_DYNSYM,0,8,sizeof(Rela));
    setSh(S_DATA,nData,1,0x3,dataVaddr,dataVaddr,dataSize,0,0,8,0);
    setSh(S_GOT,nGot,1,0x3,gotVaddr,gotVaddr,gotSize,0,0,8,0);
    setSh(S_DYNAMIC,nDynamic,6,0x3,dynOff,dynOff,dynSize,S_DYNSTR,0,8,sizeof(Elf64Dyn));
    // v0.23.66-dev: offset = address here (the image is identity-mapped), not
    // relroEnd — see writeElfBytes. With a thread-local block the .bss address
    // sits past .tbss while relroEnd stops at the end of RELRO.
    setSh(S_BSS,nBss,8,0x3,bssVaddr,bssVaddr,bssSize,0,0,8,0);
    if(hasInit)setSh(S_INIT_ARRAY,nInitArray,1,0x3,initArrVaddr,initArrVaddr,initArrSize,0,0,8,0);
    setSh(kSymIdx,nSymtab,2,0,0,symOff,symSize,kStrIdx,outSymbols.empty()?0u:1u,8,sizeof(Sym));
    setSh(kStrIdx,nStrtab,3,0,0,strOff,st.strtab.size(),0,0,1,0);
    setSh(kShstrIdx,nShstr,3,0,0,shstrOff,shstr.size(),0,0,1,0);
    if(hasDebugLine)setSh(kDlIdx,nDebugLine,1,0,0,debugLineOff,debugLineBytes.size(),0,0,1,0);
    if(hasDebugInfo){
        setSh(kDaIdx,nDebugAbbrev,1,0,0,debugAbbrevOff,debugInfo.abbrev.size(),0,0,1,0);
        setSh(kDiIdx,nDebugInfo,1,0,0,debugInfoOff,debugInfoBytes.size(),0,0,1,0);
    }
    if(hasEhFrame){
        setSh(kEfIdx,nEhFrame,1,0x2,ehFrameOff,ehFrameOff,ehFrameBytes.size(),0,0,4,0);
        setSh(kEfhIdx,nEhFrameHdr,1,0x2,ehFrameHdrOff,ehFrameHdrOff,ehFrameHdr.size(),0,0,4,0);
    }
    // v0.23.52-dev: the thread-local sections. .tdata is PROGBITS and holds the
    // initializer template; .tbss is NOBITS and holds nothing, its size living
    // only in the part of PT_TLS that is past p_filesz. Both are WAT
    // (SHF_WRITE|SHF_ALLOC|SHF_TLS) — the flags GNU ld gives them, read off this
    // machine's own compiler — and .tbss's file offset is where the file ends,
    // because it contributes no bytes.
    if(hasTdata)setSh(kTdataIdx,nTdata,1,0x1|0x2|0x400,tdataVaddr,tdataVaddr,tdataSize,0,0,tlsAlign,0);
    if(hasTbss) setSh(kTbssIdx,nTbss,8,0x1|0x2|0x400,tbssVaddr,tbssVaddr,tbssSize,0,0,tlsAlign,0);
    // v0.23.51-dev: the three GNU version sections. They ride in the read-only PT_LOAD
    // (addr == file offset, like every other loaded section here), so only the section
    // table grows. .gnu.version links to .dynsym; the other two link to .dynstr and carry
    // the single VERDEF / VERNEED count in sh_info.
    setSh(kVerBase,nGnuVersion,0x6fffffff,0x2,gnuVersionOff,gnuVersionOff,gnuVersionSize,S_DYNSYM,0,2,2);
    setSh(kVerBase+1,nGnuVersionD,0x6ffffffd,0x2,verDefOff,verDefOff,verDefSize,S_DYNSTR,2,8,0);
    setSh(kVerBase+2,nGnuVersionR,0x6ffffffe,0x2,verNeedOff,verNeedOff,verNeedSize,S_DYNSTR,1,8,0);
    Ehdr h{};initIdent(h,3);h.entry=0;h.phoff=sizeof(Ehdr);h.phentsize=sizeof(Phdr);h.phnum=(uint16_t)(4+(hasEhFrame?2:0)+(hasTls?1:0));
    h.shoff=shoff;h.shentsize=sizeof(Shdr);h.shnum=kShnumAll;h.shstrndx=kShstrIdx;
    Phdr p0{};p0.type=1;p0.flags=5;p0.offset=0;p0.vaddr=0;p0.paddr=0;p0.filesz=seg0End;p0.memsz=seg0End;p0.align=pageSize;
    // v0.23.52-dev: the writable PT_LOAD now reaches past .bss to the end of the
    // thread-local block. .tdata extends its filesz; .tbss extends only its memsz,
    // and the loader zeroes that tail for every thread it gives a block to.
    Phdr p1{};p1.type=1;p1.flags=6;p1.offset=dataVaddr;p1.vaddr=dataVaddr;p1.paddr=dataVaddr;
    p1.filesz=(hasTdata?tdataVaddr+tdataSize:relroEnd)-dataVaddr;p1.memsz=dataMemEnd-dataVaddr;p1.align=pageSize;
    Phdr p2{};p2.type=2;p2.flags=6;p2.offset=dynOff;p2.vaddr=dynOff;p2.paddr=dynOff;p2.filesz=dynSize;p2.memsz=dynSize;p2.align=8;
    // v0.23.52-dev: PT_TLS. p_filesz is the part with bytes, p_memsz the whole
    // block; the difference is .tbss, zeroed per thread. p_align is what the
    // loader aligns each thread's copy to. It sits after PT_DYNAMIC in the
    // program header table and before PT_GNU_RELRO, which describes a region
    // this segment is deliberately outside.
    Phdr ptls{};if(hasTls){ptls.type=7;ptls.flags=6;ptls.offset=tdataVaddr;ptls.vaddr=tdataVaddr;ptls.paddr=tdataVaddr;ptls.filesz=tdataSize;ptls.memsz=tlsMemEnd-tdataVaddr;ptls.align=tlsAlign;}
    Phdr p3{};p3.type=0x6474e552;p3.flags=4;p3.offset=relroVaddr;p3.vaddr=relroVaddr;p3.paddr=relroVaddr;p3.filesz=relroEnd-relroVaddr;p3.memsz=relroEnd-relroVaddr;p3.align=1;
    // The unwind table is read out of the running image, so it needs a PT_LOAD
    // of its own past every other segment — appending it to an existing one
    // would move a boundary every other offset in this file is computed from.
    Phdr p4{};if(hasEhFrame){p4.type=1;p4.flags=4;p4.offset=ehFrameOff;p4.vaddr=ehFrameOff;p4.paddr=ehFrameOff;p4.filesz=ehFrameHdrOff+ehFrameHdr.size()-ehFrameOff;p4.memsz=ehFrameHdrOff+ehFrameHdr.size()-ehFrameOff;p4.align=pageSize;}
    Phdr p5{};if(hasEhFrame){p5.type=0x6474e550u;p5.flags=4;p5.offset=ehFrameHdrOff;p5.vaddr=ehFrameHdrOff;p5.paddr=ehFrameHdrOff;p5.filesz=ehFrameHdr.size();p5.memsz=ehFrameHdr.size();p5.align=4;}
    std::ofstream o(path,std::ios::binary);if(!o)throw Error("cannot create output: "+path);
    auto pad=[&](uint64_t from,uint64_t to){if(to>from){std::vector<char> z((size_t)(to-from),0);o.write(z.data(),(std::streamsize)z.size());}};
    o.write((char*)&h,sizeof h);o.write((char*)&p0,sizeof p0);o.write((char*)&p1,sizeof p1);o.write((char*)&p2,sizeof p2);
    if(hasTls)o.write((char*)&ptls,sizeof ptls);
    o.write((char*)&p3,sizeof p3);
    if(hasEhFrame){o.write((char*)&p4,sizeof p4);o.write((char*)&p5,sizeof p5);}
    pad(sizeof(Ehdr)+h.phnum*sizeof(Phdr),textOff);
    o.write((const char*)text.data(),(std::streamsize)text.size());
    pad(textEnd,dynsymOff);o.write((const char*)dynsym.data(),(std::streamsize)dynsymSize);
    o.write(dynstr.data(),(std::streamsize)dynstrSize);
    pad(dynstrOff+dynstrSize,hashOff);o.write((const char*)hash.data(),(std::streamsize)hashSize);
    pad(hashOff+hashSize,relaOff);o.write((const char*)relas.data(),(std::streamsize)relaSize);
    // v0.23.51-dev: write the three GNU version sections immediately after .rela.dyn,
    // still inside the read-only PT_LOAD.
    o.write((const char*)gnuVersion.data(),(std::streamsize)gnuVersionSize);
    pad(gnuVersionOff+gnuVersionSize,verDefOff);o.write((const char*)verDef.data(),(std::streamsize)verDefSize);
    pad(verDefOff+verDefSize,verNeedOff);o.write((const char*)verNeed.data(),(std::streamsize)verNeedSize);
    pad(seg0End,dataVaddr);o.write((const char*)dataBytes.data(),(std::streamsize)dataSize);
    if(hasInit){pad(dataVaddr+dataSize,initArrVaddr);std::vector<uint8_t> ia(8,0);for(int k=0;k<8;++k)ia[k]=uint8_t((textVaddr+uint64_t(initOffset))>>(k*8));o.write((const char*)ia.data(),8);}
    pad((uint64_t)o.tellp(),gotVaddr);o.write((const char*)got.data(),(std::streamsize)gotSize);
    pad(gotVaddr+gotSize,dynOff);o.write((const char*)dyn.data(),(std::streamsize)dynSize);
    // v0.23.52-dev: .tdata, after .bss and therefore after RELRO — and after
    // .dynamic in the file, so the offsets keep ascending. .tbss writes nothing;
    // every byte of it is zero by definition.
    if(hasTdata){pad((uint64_t)o.tellp(),tdataVaddr);o.write((const char*)tls.data(),(std::streamsize)tdataSize);}
    pad((uint64_t)o.tellp(),symOff);o.write((const char*)st.syms.data(),(std::streamsize)symSize);
    o.write(st.strtab.data(),(std::streamsize)st.strtab.size());o.write(shstr.data(),(std::streamsize)shstr.size());
    pad((uint64_t)o.tellp(),shoff);o.write((const char*)sh.data(),(std::streamsize)(kShnumAll*sizeof(Shdr)));
    if(hasDebugLine){pad((uint64_t)o.tellp(),debugLineOff);o.write((const char*)debugLineBytes.data(),(std::streamsize)debugLineBytes.size());}
    if(hasDebugInfo){
        pad((uint64_t)o.tellp(),debugAbbrevOff);o.write((const char*)debugInfo.abbrev.data(),(std::streamsize)debugInfo.abbrev.size());
        pad((uint64_t)o.tellp(),debugInfoOff);o.write((const char*)debugInfoBytes.data(),(std::streamsize)debugInfoBytes.size());
    }
    if(hasEhFrame){
        pad((uint64_t)o.tellp(),ehFrameOff);o.write((const char*)ehFrameBytes.data(),(std::streamsize)ehFrameBytes.size());
        pad((uint64_t)o.tellp(),ehFrameHdrOff);o.write((const char*)ehFrameHdr.data(),(std::streamsize)ehFrameHdr.size());
    }
    if(!o)throw Error("failed writing shared object");
    // v0.23.81-dev (CLI-P2-2): close() flushes the stream buffer, so a full
    // disk only surfaces here for outputs smaller than the buffer. Without
    // this the destructor swallowed the ENOSPC and the command exited 0.
    // Same pattern as writeElfBytes.
    o.close();
    if(!o)throw Error("failed closing shared object: "+path);
    (void)S_NULL;
}

// ----------------------------------------------------------------------------------------------
// v0.20.0: dynamic shared objects with GNU hash, PLT/GOT and page-aligned GNU RELRO.
//
// A .so emitted here carries real dynamic-linking metadata:
//   * DT_SONAME names the object itself; every DT_NEEDED names a library it depends on;
//   * each undefined *function* gets a .plt stub plus a .got.plt slot holding an
//     R_AARCH64_JUMP_SLOT relocation, described by DT_JMPREL/DT_PLTRELSZ/DT_PLTREL/DT_PLTGOT;
//   * each undefined *object* (a global or array owned by another .so) gets a .got slot holding an
//     R_AARCH64_GLOB_DAT relocation inside the DT_RELA/DT_RELASZ/DT_RELAENT range;
//   * every global the object itself defines keeps its GOT-style address slot, fixed up by an
//     R_AARCH64_RELATIVE relocation that is counted by DT_RELACOUNT;
//   * the SysV SysV DT_HASH and GNU DT_GNU_HASH both resolve every definition, including the globals.
// The PLT is built for eager binding (DT_BIND_NOW + DT_FLAGS=DF_BIND_NOW), so no lazy-resolution
// trampoline is needed: a stub is exactly ADRP x16,page(slot) / LDR x17,[x16,#lo12(slot)] / BR x17.
std::string pltSymbol(const std::string& n){return "__aster_plt_"+n;}
std::string baseNameOf(const std::string& p){size_t s=p.find_last_of('/');return s==std::string::npos?p:p.substr(s+1);}

// Map an extern import symbol to the Android system library that provides it.
// Aster emits DT_NEEDED from this so the on-device linker (which binds PLT
// stubs eagerly, RTLD_NOW) can resolve them at dlopen() time. Without a matching
// DT_NEEDED, dlopen() aborts with "cannot locate symbol" and the NativeActivity
// host crashes on launch. C-library symbols fall back to libc.so.
std::string ndkLibraryFor(const std::string& s) {
    // Prefix tests use rfind(x,0)==0 (starts-with). NOTE: std::string::compare
    // (pos,count,cstr) compares lengths first and is NOT a prefix test, so it
    // must not be used here. Order matters: check the more specific
    // "__android_log*" (liblog) before the broader "__android*" (libandroid).
    if (s.rfind("__android_log", 0)==0) return "liblog.so";
    // Volume3: the A* native APIs are libandroid as a family
    // (AAsset/AFont/AImageReader/... included); the prefix list
    // below stays as documentation of the families seen so far.
    // Other __android_* symbols are bionic libc privates
    // (__android_get_application_target_sdk_version et al), not
    // libandroid, so they fall through to libc.
    if (s.size()>1&&s[0]=='A'&&s[1]>='A'&&s[1]<='Z')
        return "libandroid.so";
    if (s.rfind("ANativeActivity_", 0)==0) return "libandroid.so";
    if (s.rfind("AConfiguration_", 0)==0) return "libandroid.so";
    if (s.rfind("ALooper_", 0)==0) return "libandroid.so";
    if (s.rfind("AInputQueue_", 0)==0) return "libandroid.so";
    if (s.rfind("AInputEvent_", 0)==0) return "libandroid.so";
    // P5a (#1): AKeyEvent_*/AMotionEvent_* live in libandroid too
    // (NDK android/input.h); without these two prefixes they fell
    // through to libc.so and the on-device linker could not resolve
    // them from the libraries named in DT_NEEDED.
    if (s.rfind("AKeyEvent_", 0)==0) return "libandroid.so";
    if (s.rfind("AMotionEvent_", 0)==0) return "libandroid.so";
    if (s.rfind("ASensorManager", 0)==0) return "libandroid.so";
    if (s.rfind("ASensor", 0)==0) return "libandroid.so";
    if (s.rfind("AChoreographer_", 0)==0) return "libandroid.so";
    if (s.rfind("ANativeWindow_", 0)==0) return "libandroid.so";
    if (s.rfind("ASurface", 0)==0) return "libandroid.so";
    if (s.rfind("AImageReader_", 0)==0) return "libandroid.so";
    if (s.rfind("AMedia", 0)==0) return "libandroid.so";
    if (s.rfind("AHardwareBuffer_", 0)==0) return "libandroid.so";
    if (s.rfind("AStorageManager", 0)==0) return "libandroid.so";
    if (s.rfind("ARect_", 0)==0) return "libandroid.so";
    if (s.rfind("ADataSpace_", 0)==0) return "libandroid.so";
    if (s=="dlopen"||s=="dlsym"||s=="dlclose"||s=="dlerror"||s=="dladdr"||s=="dl_iterate_phdr") return "libdl.so";
    static const char* kMath[]={"sin","cos","tan","sqrt","pow","exp","log","log10","fabs","floor","ceil","fmod","atan","asin","acos","atan2","sinh","cosh","tanh","hypot","round","trunc",
    // v0.23.15-dev: lrint* family. The native_touch example captures a C
    // `float` return value (AMotionEvent_getX/Y leaves the value in s0) by
    // calling the zero-argument lrintf right after: lrintf reads its argument
    // from s0 and returns a long in x0, which Aster's i32 return convention
    // (low 32 bits of x0) reads exactly for screen coordinates. That bridge
    // only works if lrintf resolves, which needs libm.so in DT_NEEDED.
    "lrintf","lrint","llrint","llrintf",nullptr};
    for (int i=0;kMath[i];++i) if (s==kMath[i]) return "libm.so";
    return "libc.so";
}


size_t writeSharedObjectDyn(const std::string& path,std::vector<uint8_t>& text,
                          const std::vector<LinkPending>& pendingIn,SoDynSpec spec,
                          // v0.23.54-dev: page size for the loadable segments (see writeElfBytes
                          // for the Android 16 KB reasoning). Default 4096 keeps bytes identical.
                          uint64_t pageSize,AntiTamperReport* antiReport){
    if(text.empty())throw Error("cannot write a shared object without code");
    if(spec.exports.empty())throw Error("shared object must export at least one function");
    // v0.23.52-dev: split the incoming globals the same way the SysV writer does.
    // A thread-local must not reach .dynsym (it has no version index, no hash
    // bucket and no address the loader can bind) — it is reached through a
    // global-dynamic descriptor pair — so it leaves the list before anything below
    // counts, hashes or indexes it.
    std::vector<ObjectLayout::GlobalDef> globals;
    std::vector<ObjectLayout::GlobalDef> tlsGlobals;
    for(const auto& g:spec.globals){ if(g.kind==4||g.kind==5) tlsGlobals.push_back(g); else globals.push_back(g); }
    const size_t nTls=tlsGlobals.size();
    const bool hasTdata=!spec.tls.empty(),hasTbss=spec.tbssSize>0,hasTls=hasTdata||hasTbss||nTls>0;
    const size_t nExp=spec.exports.size(),nDef=globals.size();
    // Export restriction: hidden functions and (when
    // restrictGlobals) unlisted globals stay out of .dynsym.
    // Their GOT slots, relocations and internal references are
    // resolved exactly as before; only the dynamic name goes.
    std::vector<char> globalExported(nDef,1);
    size_t nDefExp=nDef;
    if(spec.restrictGlobals){
        nDefExp=0;
        for(size_t i=0;i<nDef;++i){
            globalExported[i]=spec.exportedGlobals.count(globals[i].name)?1:0;
            if(globalExported[i])nDefExp++;
        }
    }
    const size_t nIF=spec.importFuncs.size(),nIO=spec.importObjects.size(),nIT=spec.importTlsObjects.size(),nFunc=spec.funcAddrRefs.size();
    // A name cannot be both a function/object import and a
    // thread-local import: one .dynsym entry cannot carry two
    // types, and the descriptor would bind the wrong one.
    for(const auto& n:spec.importTlsObjects){
        for(const auto& m:spec.importFuncs)
            if(n==m)throw Error("symbol '"+n+"' is imported both as a function and as a thread-local");
        for(const auto& m:spec.importObjects)
            if(n==m)throw Error("symbol '"+n+"' is imported both as an object and as a thread-local");
    }
    // GOT relaxation (see SoDynSpec::relaxGot): hidden defined
    // globals and hidden address-taken functions lose their slot.
    // A plain global spelled __aster_tls_* is excluded: its GAT
    // name collides with a thread-local's descriptor name, and
    // that ambiguity must keep the historical slot.
    // Name membership as hash sets of views into spec
    // storage (perf-energy7-joint): the std::set forms paid
    // a tree walk plus a substr allocation per relocation.
    std::unordered_set<std::string_view> relaxNames;
    size_t nGotGlobals=nDef,nGotFunc=nFunc;
    if(spec.relaxGot){
        std::unordered_set<std::string_view> exportNames;
        for(const auto& e:spec.exports)exportNames.insert(e.name);
        nGotGlobals=0;
        for(size_t i=0;i<nDef;++i){
            if(!globalExported[i]&&globals[i].name.compare(0,12,"__aster_tls_")!=0)
                relaxNames.insert(globals[i].name);
            else ++nGotGlobals;
        }
        nGotFunc=0;
        for(const auto& name:spec.funcAddrRefs){
            if(!exportNames.count(name))relaxNames.insert(name);
            else ++nGotFunc;
        }
    }
    const bool hasDebugLine=!spec.debugLine.empty();
    // Compact layout (R8): see SoDynSpec::compactLayout. Debug /
    // eh_frame images keep the historical layout; asking for
    // both is a caller bug, refused rather than silently
    // producing a layout the debug address maps do not describe.
    const bool compact=spec.compactLayout;
    if(compact&&(hasDebugLine||!spec.debugInfo.empty()||
                 !spec.ehFrame.empty()))
        throw Error("compact ELF layout does not combine with "
                    "debug/eh_frame sections; refusing to link");
    const uint32_t gnuSymOffset=1, gnuBloomShift=6;
    auto gnuHashName=[](const char* q)->uint32_t{uint32_t h=5381;for(;*q;++q)h=h*33u+(uint8_t)*q;return h;};
    // kind: 0 = export, 1 = ordinary global, 2 = thread-local (STT_TLS).
    // A thread-local gets a defined STT_TLS .dynsym entry only when
    // it is exported (no export restriction, or named in
    // exportedGlobals): the TLSDESC descriptor relocation then
    // references it with st_value = block offset, addend 0 (P5
    // greeting rounds 1-3: initial-exec refused by bionic dlopen,
    // trad global-dynamic returned a small integer on device in
    // both its STN_UNDEF and defined-symbol forms, while
    // glibc/qemu stayed green). Under export restriction the
    // thread-locals are internal like every other hidden
    // definition, and the descriptor takes the hidden/local form
    // reference linkers emit for a hidden TLS variable (checked
    // against aarch64-linux-gnu-gcc -mtls-dialect=desc and clang
    // --target=aarch64-linux-android30, 2026-12-15): no .dynsym
    // entry, R_AARCH64_TLSDESC with symbol index 0 and addend =
    // block offset. That leaked 11-12 names (~450 B of
    // dynsym/dynstr/gnu.hash) into every release package whose
    // exports were otherwise restricted to the platform entries.
    std::vector<char> tlsExported(nTls,1);
    size_t nTlsExp=nTls;
    if(spec.restrictGlobals){
        nTlsExp=0;
        for(size_t i=0;i<nTls;++i){
            tlsExported[i]=
                spec.exportedGlobals.count(tlsGlobals[i].name)?1:0;
            if(tlsExported[i])nTlsExp++;
        }
    }
    struct GnuDef { int kind; size_t sourceIndex; uint32_t hash; uint32_t bucket; std::string name; };
    const size_t nGnuDef=nExp+nDefExp+nTlsExp;
    // Size2 (2026-12-16): the compact release shape carries a
    // minimal GNU hash (one bucket, one bloom word). The table
    // is mostly hash-value entropy that deflate cannot shrink
    // (232 B raw / ~210 stored on the template for ~30 defined
    // symbols); a single bucket makes lookup a short chain scan
    // over those symbols, which is all ART/dlsym ever do here.
    // Non-compact links keep the historical sizing.
    const uint32_t gnuBucketCount=compact?1u:
        (uint32_t)std::max<size_t>(1,nGnuDef/2);
    const uint32_t gnuBloomCount=compact?1u:
        [&](){uint32_t n=1;while(n<std::max<size_t>(1,(nGnuDef+7)/8))n<<=1;return n;}();
    // The TLS dynsym name is the variable's own name, as GNU ld emits,
    // unless taken by an export/global/import/another thread-local; then
    // it is mangled, because the descriptor relocations bind by index and
    // must not collide with or interpose the other definition.
    std::vector<std::string> tlsDynName(nTls);
    {
        std::set<std::string> taken;
        for(const auto& e:spec.exports)taken.insert(e.name);
        for(const auto& g:globals)taken.insert(g.name);
        for(const auto& n:spec.importFuncs)taken.insert(n);
        for(const auto& n:spec.importObjects)taken.insert(n);
        for(const auto& n:spec.importTlsObjects)taken.insert(n);
        for(size_t i=0;i<nTls;++i){
            std::string name=tlsGlobals[i].name;
            if(taken.count(name))name="__aster_tls_"+name;
            while(taken.count(name))name+="_";
            taken.insert(name);
            tlsDynName[i]=name;
        }
    }
    std::vector<GnuDef> gnuDefs; gnuDefs.reserve(nGnuDef);
    for(size_t i=0;i<nExp;++i){uint32_t h=gnuHashName(spec.exports[i].name.c_str());gnuDefs.push_back({0,i,h,h%gnuBucketCount,spec.exports[i].name});}
    for(size_t i=0;i<nDef;++i)if(globalExported[i]){uint32_t h=gnuHashName(globals[i].name.c_str());gnuDefs.push_back({1,i,h,h%gnuBucketCount,globals[i].name});}
    for(size_t i=0;i<nTls;++i)if(tlsExported[i]){uint32_t h=gnuHashName(tlsDynName[i].c_str());gnuDefs.push_back({2,i,h,h%gnuBucketCount,tlsDynName[i]});}
    std::stable_sort(gnuDefs.begin(),gnuDefs.end(),[](const GnuDef& a,const GnuDef& b){return a.bucket<b.bucket;});
    std::map<std::string,uint32_t> dynIndex;
    std::vector<uint32_t> tlsDynIndex(nTls,0);
    for(size_t i=0;i<gnuDefs.size();++i){
        dynIndex[gnuDefs[i].name]=gnuSymOffset+(uint32_t)i;
        if(gnuDefs[i].kind==2)tlsDynIndex[gnuDefs[i].sourceIndex]=gnuSymOffset+(uint32_t)i;
    }
    // v0.23.81-dev (ELF-P2-2): one name may arrive as both a PLT function
    // import and a GOT object import (one TU calls `extern fn f`, another
    // reads `extern let f`). .dynsym must hold it once: the old code indexed
    // the two lists independently, so the second mapping overwrote the first
    // in dynIndex and the first slot stayed an empty-named NOTYPE entry that
    // the SysV hash then hashed as "". A name already seen as an import keeps
    // its first slot; a name that also names a definition still gets a fresh
    // import slot (the definition itself is filled positionally and stays
    // intact), so only the import/import double-mapping is folded away.
    std::set<std::string> importSeen;
    uint32_t nextDyn=gnuSymOffset+(uint32_t)gnuDefs.size();
    for(size_t i=0;i<nIF;++i)if(importSeen.insert(spec.importFuncs[i]).second)dynIndex[spec.importFuncs[i]]=nextDyn++;
    for(size_t i=0;i<nIO;++i)if(importSeen.insert(spec.importObjects[i]).second)dynIndex[spec.importObjects[i]]=nextDyn++;
    for(size_t i=0;i<nIT;++i)if(importSeen.insert(spec.importTlsObjects[i]).second)dynIndex[spec.importTlsObjects[i]]=nextDyn++;
    const size_t nDynImp=importSeen.size();
    const bool hasInit=spec.initOffset>=0;
    // Calls to an imported function are retargeted at that function's PLT stub before resolution.
    std::vector<LinkPending> pending=pendingIn;
    std::unordered_set<std::string_view> importFuncSet;
    for(const auto& n:spec.importFuncs)importFuncSet.insert(n);
    for(auto& r:pending)if(r.type==283&&importFuncSet.count(r.symbol))r.symbol=pltSymbol(r.symbol);

    // ---- NOP compaction (2026-12-14) ----------------------------------
    // GOT relaxation turns each hidden definition's ADRP/ADD/LDR
    // triple into ADRP/ADD/NOP (template: 2,670 NOPs, 10.7 KB of
    // .text), and the weak patcher leaves MOVZ/NOP[/NOP]. Under
    // relaxGot those dead instructions are removed outright and
    // every PC-relative instruction in .text is fixed up by full
    // decode (B/BL, B.cond, CBZ/CBNZ, TBZ/TBNZ, ADR, LDR literal;
    // ADRP only at a relocation site, where resolution below
    // recomputes it). Relocation patch sites are not decoded --
    // resolveRelocations recomputes them from the (remapped)
    // symbol offsets -- only their patch offsets move. Anything
    // the fixer does not model (a PC-relative target outside
    // .text, a bare ADRP, an addend reaching past a removed
    // instruction, a removable site that is not a NOP) fails the
    // link closed naming the offset: a guessed fixup ships a
    // branch into the wrong instruction. Debug/eh_frame images
    // keep their NOPs (their address maps are not rewritten).
    // Runtime-slim (2026-12-15) rides the same removal/remap
    // framework for two more dead-code shapes, measured on the
    // template .text (64,756 B): peephole dead instructions
    // (B .+4 x401, identity MOV Xd,Xd x184; the W form is NOT
    // dead -- MOV Wd,Wd is the UXTW zero-extension codegen emits
    // for u32->u64, codegen.h, so it stays) and T0 identical-code
    // folding of byte-identical hidden functions under the
    // conservative rules at the fold site below.
    size_t compactedCount=0;
    std::set<uint64_t> compactedRelaxPatches; // new ADRP patch offsets
    if(spec.relaxGot&&spec.debugLine.empty()&&spec.debugInfo.empty()&&
       spec.ehFrame.empty()){
        if(text.size()%4)throw Error("NOP compaction: .text size "+
            std::to_string(text.size())+" is not instruction aligned");
        auto wordAt=[&](uint64_t off)->uint32_t{
            uint32_t w;
            std::memcpy(&w,text.data()+(size_t)off,4);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
            w=__builtin_bswap32(w);
#endif
            return w;
        };
        // Patch/removed membership as word bitmaps
        // (perf-energy7-joint): every peephole below scans
        // the whole .text and asked two std::set<uint64_t>
        // per instruction word. Bitmap answers are the same
        // membership; range questions (any patch in a body,
        // any removal before a target) go through prefix
        // sums built once each set is final.
        const size_t nWords=text.size()/4;
        std::vector<uint8_t> patchBmp(nWords,0),removedBmp(nWords,0);
        size_t removedCount=0;
        for(const auto& r:pending)
            if(r.patch%4==0&&r.patch/4<nWords)
                patchBmp[(size_t)(r.patch/4)]=1;
        std::vector<uint32_t> patchPrefix(nWords+1,0);
        for(size_t i=0;i<nWords;++i)
            patchPrefix[i+1]=patchPrefix[i]+patchBmp[i];
        auto isPatch=[&](uint64_t off)->bool{
            return off%4==0&&off/4<nWords&&patchBmp[(size_t)(off/4)];
        };
        auto isRemoved=[&](uint64_t off)->bool{
            return off%4==0&&off/4<nWords&&removedBmp[(size_t)(off/4)];
        };
        auto insertRemoved=[&](uint64_t off)->bool{
            if(isRemoved(off))return false;
            removedBmp[(size_t)(off/4)]=1;
            ++removedCount;
            return true;
        };
        // Pair-fusion rewrites (size-20261219b): offset -> the
        // fused instruction word that replaces the pair's first
        // instruction; the second joins `removed`. Applied at
        // rebuild below; fused words are never PC-relative and
        // never patch sites, so no fixup reads them.
        std::map<uint64_t,uint32_t> rewritten;
        std::set<uint64_t> relaxAdrps; // old ADRP offsets whose LDR goes
        for(const auto& r:pending){
            if(r.type!=275)continue;
            if(r.symbol.compare(0,12,"__aster_gat_")!=0)continue;
            if(!relaxNames.count(std::string_view(r.symbol).substr(12)))continue;
            // Size2: the triple may sit in any register (codegen
            // materializes into the destination temporary, not
            // only x16): ADRP Rd / ADD Rd,Rd / LDR Rd,[Rd].
            const uint32_t rd=r.patch+12<=text.size()?
                (wordAt(r.patch)&31u):31u;
            if(r.patch+12>text.size()||
               wordAt(r.patch+8)!=(0xf9400000u|(rd<<5)|rd)||
               (wordAt(r.patch+4)&0xff8003ffu)!=(0x91000000u|(rd<<5)|rd))
                throw Error("NOP compaction: relaxed site for '"+
                    r.symbol.substr(12)+"' does not end in LDR Rd,[Rd]; refusing to compact");
            if(!insertRemoved(r.patch+8))
                throw Error("NOP compaction: duplicate removable site at .text offset "+
                    std::to_string(r.patch+8));
            relaxAdrps.insert(r.patch);
        }
        // ---- T0 identical-code folding (runtime-slim) ---------------
        // Fold a hidden function into a byte-identical earlier one
        // only when nothing can tell them apart: no relocation
        // patch inside either body (identical bytes with different
        // patch targets are not identical code), no address taken
        // (funcAddrRefs, data relocations, non-call pending
        // references -- address identity is observable), not the
        // init entry, no overlap with any other defined function,
        // every PC-relative instruction inside targets inside the
        // body (a relative branch out of the body lands elsewhere
        // from the canonical copy), and no PC-relative instruction
        // outside targets inside the duplicate (the remap would
        // land it past the removed body, not on the canonical).
        // Call sites (type 283, addend 0) retarget to the
        // canonical name; the duplicate's whole range joins the
        // removed set and its hidden entry is repointed at the
        // canonical after remapping. Anything outside this shape
        // simply does not fold.
        std::map<std::string,std::string> foldedTo;
        {
            auto signExt=[&](uint32_t v,int bits)->int64_t{
                const uint32_t sign=1u<<(bits-1);
                return int64_t(int32_t((v^sign)-sign));
            };
            // PC-relative target of a non-patch instruction, or
            // -1 when the word is not PC-relative. A bare ADRP
            // reports -2 (unmodelled here; compaction refuses it
            // later if it survives).
            auto pcRelTarget=[&](uint32_t w,uint64_t off)->int64_t{
                if((w>>26)==0x05||(w>>26)==0x25)
                    return (int64_t)off+signExt(w&0x3ffffffu,26)*4;
                if((w>>24)==0x54&&!(w&0x10u))
                    return (int64_t)off+signExt((w>>5)&0x7ffffu,19)*4;
                if(((w>>24)&0x7eu)==0x34)
                    return (int64_t)off+signExt((w>>5)&0x7ffffu,19)*4;
                if(((w>>24)&0x7eu)==0x36)
                    return (int64_t)off+signExt((w>>5)&0x3fffu,14)*4;
                if((w&0x1f000000u)==0x10000000u){
                    if(w&0x80000000u)return -2;
                    const uint32_t imm21=((w>>5)&0x7ffffu)<<2|((w>>29)&0x3u);
                    return (int64_t)off+signExt(imm21,21);
                }
                if(((w>>24)&0x3fu)==0x18||((w>>24)&0x3fu)==0x1c)
                    return (int64_t)off+signExt((w>>5)&0x7ffffu,19)*4;
                return -1;
            };
            // Precompute once (candidate count x .text would be
            // quadratic on a whole-library link): every non-patch
            // PC-relative (source,target) pair, and the names any
            // address-taking reference mentions.
            std::vector<std::pair<uint64_t,int64_t>> pcRels;
            for(uint64_t off=0;off+4<=text.size();off+=4){
                if(isPatch(off))continue;
                const int64_t tgt=pcRelTarget(wordAt(off),off);
                if(tgt!=-1)pcRels.push_back({off,tgt});
            }
            // Candidate checks indexed both ways
            // (perf-energy7-joint): the per-candidate scan of
            // every pcRel was quadratic in candidate count.
            // pcRels is offset-sorted by construction (the
            // internal range is a binary-search slice); the
            // by-target copy answers "who branches into
            // [lo,hi)" the same way. The bad conditions are
            // unchanged.
            std::vector<std::pair<int64_t,uint64_t>> pcByTarget;
            pcByTarget.reserve(pcRels.size());
            for(const auto& pr:pcRels)
                if(pr.second>=0)pcByTarget.push_back({pr.second,pr.first});
            std::sort(pcByTarget.begin(),pcByTarget.end());
            // Export-overlap index: offsets sorted, prefix
            // maximum end; overlap with [lo,hi) iff some
            // export starts before hi and the largest end
            // among those passes lo.
            std::vector<std::pair<uint64_t,uint64_t>> expRanges;
            expRanges.reserve(spec.exports.size());
            for(const auto& o:spec.exports)
                expRanges.push_back({o.offset,o.offset+o.size});
            std::sort(expRanges.begin(),expRanges.end());
            std::vector<uint64_t> expMaxEnd(expRanges.size(),0);
            for(size_t i=0;i<expRanges.size();++i)
                expMaxEnd[i]=std::max(expRanges[i].second,
                                      i?expMaxEnd[i-1]:0);
            std::unordered_set<std::string_view> addrTaken;
            for(const auto& n:spec.funcAddrRefs)addrTaken.insert(n);
            for(const auto& r:pending){
                if(r.type!=283||r.addend!=0)addrTaken.insert(r.symbol);
                if(r.symbol.compare(0,12,"__aster_gat_")==0)
                    addrTaken.insert(std::string_view(r.symbol).substr(12));
            }
            for(const auto& r:spec.dataRelocs)addrTaken.insert(r.symbol);
            std::vector<const SoExport*> cand;
            for(const auto& e:spec.hiddenFuncs)cand.push_back(&e);
            std::stable_sort(cand.begin(),cand.end(),
                [](const SoExport* a,const SoExport* b){
                    return a->offset<b->offset;});
            // Canonical bodies by content hash
            // (perf-energy7-joint): the map key copied every
            // candidate body and tree-compared bytes per
            // lookup. Hash hits still compare the full bytes
            // against the canonical body in .text, and the
            // first canonical in candidate order wins, as
            // before.
            struct CanonBody{uint64_t lo,size;const std::string* name;};
            std::unordered_map<uint64_t,std::vector<CanonBody>> canonicalOf;
            for(size_t ci=0;ci<cand.size();++ci){
                const SoExport* e=cand[ci];
                const uint64_t lo=e->offset,hi=e->offset+e->size;
                if(e->size<8||e->size%4||lo%4||hi>text.size())continue;
                if(addrTaken.count(e->name))continue;
                if(spec.initOffset>=(int64_t)lo&&
                   spec.initOffset<(int64_t)hi)continue;
                // No fallthrough in or out: the body must end in
                // RET/BR (a tail B out is already excluded by the
                // PC-relative scan), and the instruction before
                // it must not fall through into it.
                {
                    const uint32_t last=wordAt(hi-4);
                    const bool endsOut=
                        (last&0xfffffc1fu)==0xd65f0000u||  // RET
                        (last&0xfffffc1fu)==0xd61f0000u;   // BR
                    if(!endsOut)continue;
                    if(lo>0){
                        const uint32_t prev=wordAt(lo-4);
                        const bool prevOut=
                            (prev&0xfffffc1fu)==0xd65f0000u||
                            (prev&0xfffffc1fu)==0xd61f0000u||
                            ((prev>>26)==0x05&&
                             !isPatch(lo-4));
                        if(!prevOut)continue;
                    }
                }
                bool bad=false;
                {
                    const size_t before=(size_t)(std::lower_bound(
                        expRanges.begin(),expRanges.end(),hi,
                        [](const std::pair<uint64_t,uint64_t>& r,
                           uint64_t v){return r.first<v;})-
                        expRanges.begin());
                    if(before>0&&expMaxEnd[before-1]>lo)bad=true;
                }
                // Sorted by offset: any hidden overlap shows up
                // against a neighbour.
                if(ci>0&&cand[ci-1]->offset+cand[ci-1]->size>lo)
                    bad=true;
                if(ci+1<cand.size()&&cand[ci+1]->offset<hi)bad=true;
                if(patchPrefix[(size_t)(hi/4)]-
                   patchPrefix[(size_t)(lo/4)]>0)bad=true;
                if(bad)continue;
                {
                    auto first=std::lower_bound(
                        pcRels.begin(),pcRels.end(),lo,
                        [](const std::pair<uint64_t,int64_t>& pr,
                           uint64_t v){return pr.first<v;});
                    for(auto it=first;it!=pcRels.end()&&it->first<hi;++it){
                        const int64_t tgt=it->second;
                        if(tgt==-2||(tgt>=0&&
                           (tgt<(int64_t)lo||tgt>=(int64_t)hi))){
                            bad=true;break;
                        }
                    }
                }
                if(!bad){
                    auto first=std::lower_bound(
                        pcByTarget.begin(),pcByTarget.end(),
                        (int64_t)lo,
                        [](const std::pair<int64_t,uint64_t>& pr,
                           int64_t v){return pr.first<v;});
                    for(auto it=first;it!=pcByTarget.end()&&
                        it->first<(int64_t)hi;++it){
                        if(it->second<lo||it->second>=hi){
                            bad=true;break;
                        }
                    }
                }
                if(bad)continue;
                uint64_t bodyHash=1469598103934665603ull^e->size;
                for(uint64_t k=0;k<e->size;++k){
                    bodyHash^=text[(size_t)(lo+k)];
                    bodyHash*=1099511628211ull;
                }
                const CanonBody* canon=nullptr;
                for(const auto& cb:canonicalOf[bodyHash]){
                    if(cb.size==e->size&&
                       std::memcmp(text.data()+(size_t)cb.lo,
                                   text.data()+(size_t)lo,
                                   (size_t)e->size)==0){
                        canon=&cb;
                        break;
                    }
                }
                if(!canon){
                    canonicalOf[bodyHash].push_back({lo,e->size,&e->name});
                    continue;
                }
                foldedTo[e->name]=*canon->name;
                for(uint64_t off=lo;off<hi;off+=4)insertRemoved(off);
            }
            if(!foldedTo.empty())
                for(auto& r:pending){
                    auto it=foldedTo.find(r.symbol);
                    if(it!=foldedTo.end())r.symbol=it->second;
                }
        }
        // ---- Peephole dead instructions (runtime-slim) --------------
        // B .+4 branches to the fallthrough instruction; MOV
        // Xd,Xd (ORR Xd,XZR,Xd or ADD Xd,Xd,#0, neither sets
        // flags) writes the register it reads. Removing either
        // keeps execution identical, and a branch landing on one
        // remaps to the next kept instruction, where execution
        // would have arrived anyway. Patch sites are never
        // touched (their word is a relocation placeholder), and
        // the W identity form stays: it zero-extends (UXTW).
        for(uint64_t off=0;off+4<=text.size();off+=4){
            if(isPatch(off)||isRemoved(off))continue;
            const uint32_t w=wordAt(off);
            const bool deadBranch=w==0x14000001u;
            const bool deadMov=
                ((w&0xffe0ffe0u)==0xaa0003e0u&&
                 ((w>>16)&31u)==(w&31u))||
                ((w&0xfffffc00u)==0x91000000u&&
                 ((w>>5)&31u)==(w&31u));
            if(deadBranch||deadMov)insertRemoved(off);
        }
        // ---- Spill/reload peephole (size2, 2026-12-16) ---------
        // The stack-slot codegen spills a value to its frame slot
        // and reloads it into the same register as the very next
        // instruction (str Xt,[sp,#k] ; ldr Xt,[sp,#k]), and the
        // mirror pair after a slot read (ldr ; str same slot).
        // The second instruction of either pair rewrites a value
        // that is already there, so it removes cleanly -- but
        // only when control can reach it solely by falling
        // through the first: a branch target or function entry
        // on the second instruction arrives with an unrelated
        // register value, so those sites stay. Only the
        // unsigned-immediate load/store forms with Rn=sp, equal
        // size/V/opc pairing (store opc 00, load opc 01), equal
        // Rt and equal imm12 qualify; the slot is frame-private,
        // so no aliasing or volatility question arises. The
        // transform also stays out of any function an addend
        // relocation reaches into, where a removal would trip
        // the addend audit below and fail a link that used to
        // succeed. (Tail outlining of the repeated frame
        // epilogue was measured and rejected in this round: raw
        // .text fell 8,192 B but the deflated package grew
        // 893 B, because the identical epilogue bytes already
        // compress to almost nothing while each B to the shared
        // copy carries a unique offset.)
        {
            auto signExt2=[&](uint32_t v,int bits)->int64_t{
                const uint32_t sign=1u<<(bits-1);
                return int64_t(int32_t((v^sign)-sign));
            };
            auto pcRelTarget2=[&](uint32_t w,uint64_t off)->int64_t{
                if((w>>26)==0x05||(w>>26)==0x25)
                    return (int64_t)off+signExt2(w&0x3ffffffu,26)*4;
                if((w>>24)==0x54&&!(w&0x10u))
                    return (int64_t)off+signExt2((w>>5)&0x7ffffu,19)*4;
                if(((w>>24)&0x7eu)==0x34)
                    return (int64_t)off+signExt2((w>>5)&0x7ffffu,19)*4;
                if(((w>>24)&0x7eu)==0x36)
                    return (int64_t)off+signExt2((w>>5)&0x3fffu,14)*4;
                if((w&0x1f000000u)==0x10000000u){
                    if(w&0x80000000u)return -2;
                    const uint32_t imm21=((w>>5)&0x7ffffu)<<2|((w>>29)&0x3u);
                    return (int64_t)off+signExt2(imm21,21);
                }
                if(((w>>24)&0x3fu)==0x18||((w>>24)&0x3fu)==0x1c)
                    return (int64_t)off+signExt2((w>>5)&0x7ffffu,19)*4;
                return -1;
            };
            // Entry-point membership as a word bitmap
            // (perf-energy7-joint): entryPoint() is asked
            // per instruction word by three peepholes.
            // Targets/starts that are not word offsets
            // inside .text can never equal a queried
            // offset, so dropping them is exact.
            std::vector<uint8_t> entryBmp(nWords,0);
            auto markEntry=[&](uint64_t off){
                if(off%4==0&&off/4<nWords)
                    entryBmp[(size_t)(off/4)]=1;
            };
            for(uint64_t off=0;off+4<=text.size();off+=4){
                if(isPatch(off)||isRemoved(off))continue;
                const int64_t tgt=pcRelTarget2(wordAt(off),off);
                if(tgt>=0)markEntry((uint64_t)tgt);
            }
            std::map<std::string,std::pair<uint64_t,uint64_t>> textRanges;
            for(const auto& e:spec.exports){
                markEntry(e.offset);
                textRanges[e.name]={e.offset,e.offset+e.size};
            }
            for(const auto& e:spec.hiddenFuncs){
                markEntry(e.offset);
                textRanges[e.name]={e.offset,e.offset+e.size};
            }
            if(spec.initOffset>=0)markEntry((uint64_t)spec.initOffset);
            std::vector<std::pair<uint64_t,uint64_t>> addendRanges;
            auto noteAddend=[&](const std::string& sym,int64_t addend){
                if(addend==0)return;
                auto it=textRanges.find(sym);
                if(it!=textRanges.end())addendRanges.push_back(it->second);
            };
            for(const auto& r:pending)noteAddend(r.symbol,r.addend);
            for(const auto& r:spec.dataRelocs)noteAddend(r.symbol,r.addend);
            // Merged addend intervals + binary search
            // (perf-energy7-joint): the linear scan ran per
            // peephole candidate. Merging preserves the
            // union the overlap test asks about.
            std::sort(addendRanges.begin(),addendRanges.end());
            std::vector<std::pair<uint64_t,uint64_t>> addendMerged;
            for(const auto& rg:addendRanges){
                if(!addendMerged.empty()&&
                   rg.first<=addendMerged.back().second)
                    addendMerged.back().second=
                        std::max(addendMerged.back().second,rg.second);
                else addendMerged.push_back(rg);
            }
            auto inAddendRange=[&](uint64_t lo,uint64_t hi){
                const size_t idx=(size_t)(std::upper_bound(
                    addendMerged.begin(),addendMerged.end(),lo,
                    [](uint64_t v,
                       const std::pair<uint64_t,uint64_t>& rg){
                        return v<rg.second;
                    })-addendMerged.begin());
                return idx<addendMerged.size()&&
                       addendMerged[idx].first<hi;
            };
            auto entryPoint=[&](uint64_t off){
                return off%4==0&&off/4<nWords&&
                       entryBmp[(size_t)(off/4)];
            };
            // Spill/reload pairs.
            auto ldstSp=[&](uint32_t w,int& opc)->bool{
                if(((w>>27)&7u)!=7u||((w>>24)&3u)!=1u)return false;
                if(((w>>5)&31u)!=31u)return false; // Rn = sp
                opc=(int)((w>>22)&3u);
                return opc==0||opc==1;
            };
            for(uint64_t off=0;off+8<=text.size();off+=4){
                if(isPatch(off)||isPatch(off+4))continue;
                if(isRemoved(off)||isRemoved(off+4))continue;
                const uint32_t a=wordAt(off),b=wordAt(off+4);
                int opcA=0,opcB=0;
                if(!ldstSp(a,opcA)||!ldstSp(b,opcB))continue;
                if(opcA==opcB)continue;
                // Same size, V, imm12 and Rt: a and b differ only
                // in the opc field.
                if((a&~0x00c00000u)!=(b&~0x00c00000u))continue;
                if(entryPoint(off+4))continue;
                if(inAddendRange(off,off+8))continue;
                insertRemoved(off+4);
            }
            // ---- Redundant reload peephole (size-next) ----------
            // The pair rule above only catches a reload directly
            // after its spill. The stack-slot codegen also
            // reloads a slot into the register that already holds
            // it a few instructions later (418 sites on the
            // template, ~118 B deflated measured). Track, within
            // a straight-line run, which register holds each
            // 8-byte frame slot's value; a 64-bit ldr Xt,[sp,#k]
            // whose slot is tracked to Xt rewrites the value
            // already there and removes. Soundness is by
            // whitelist: only instruction forms decoded exactly
            // below let tracking continue (their register write,
            // if any, invalidates that register's slots); every
            // other form -- calls, branches, patch sites, entry
            // points, removed instructions, non-sp stores (a
            // frame slot's address may have escaped), writeback
            // or pair load/stores, FP/SIMD -- clears the table.
            // Partial-width sp stores invalidate the overlapped
            // slot; partial loads write their register.
            {
                // Slot -> register tracking in a flat array
                // (perf-energy7-joint): tracked slots are
                // 8-byte frame slots (imm12<<3, at most
                // 4096 of them); the std::map form paid a
                // tree walk per load/store and a full-map
                // scan with node chasing per register write.
                // activeSlots lists slots ever set since the
                // last clear so clear/clearReg stay
                // proportional to the tracked set.
                std::vector<int32_t> slotReg(4096,-1);
                std::vector<uint32_t> activeSlots;
                auto slotClearAll=[&]{
                    for(uint32_t idx:activeSlots)slotReg[idx]=-1;
                    activeSlots.clear();
                };
                auto clearReg=[&](uint32_t rd){
                    size_t keep=0;
                    for(size_t i=0;i<activeSlots.size();++i){
                        const uint32_t idx=activeSlots[i];
                        if(slotReg[idx]==(int32_t)rd)slotReg[idx]=-1;
                        else if(slotReg[idx]>=0)
                            activeSlots[keep++]=idx;
                    }
                    activeSlots.resize(keep);
                };
                auto slotSet=[&](uint64_t slot,uint32_t rd){
                    const uint32_t idx=(uint32_t)(slot/8);
                    if(slotReg[idx]<0)activeSlots.push_back(idx);
                    slotReg[idx]=(int32_t)rd;
                };
                for(uint64_t off=0;off+4<=text.size();off+=4){
                    if(entryPoint(off))slotClearAll();
                    if(isPatch(off)||isRemoved(off)){
                        slotClearAll();
                        continue;
                    }
                    const uint32_t w=wordAt(off);
                    const uint32_t rd=w&31u;
                    const uint32_t rn=(w>>5)&31u;
                    // Unsigned-immediate load/store, V=0:
                    // size[31:30] 111 0 01 opc[23:22] imm12 rn rt.
                    // The mask must include the V bit (26): with
                    // 0x3b000000 an FP str d0,[sp,#8] matched the
                    // GP form and the pair fusion below rewrote
                    // str x0,[sp]; str d0,[sp,#8] as stp x0,x0,
                    // overwriting the first double argument slot
                    // with the self pointer (HUI P0 device15
                    // 2026-12-21: root measure width 0, child
                    // rect (0,0,0,48), components invisible;
                    // Linux static PIE never runs this linker
                    // path, so headless probes stayed green).
                    if((w&0x3f000000u)==0x39000000u){
                        const uint32_t size=w>>30;
                        const uint32_t opc=(w>>22)&3u;
                        const uint64_t slot=
                            uint64_t((w>>10)&0xfffu)<<size;
                        if(opc==2||opc==3){ // sign-extending loads
                            if(rn!=31)clearReg(rd);
                            else clearReg(rd);
                            continue;
                        }
                        if(rn==31){
                            if(size==3&&opc==1&&rd!=31){
                                if(slotReg[(size_t)(slot/8)]==(int32_t)rd&&
                                   !entryPoint(off)&&
                                   !inAddendRange(off,off+4)){
                                    insertRemoved(off);
                                    continue;
                                }
                                clearReg(rd);
                                slotSet(slot,rd);
                            }else if(size==3&&opc==0){
                                if(rd==31)slotReg[(size_t)(slot/8)]=-1;
                                else{
                                    clearReg(rd);
                                    slotSet(slot,rd);
                                }
                            }else if(opc==0){
                                // Partial store: invalidate the
                                // overlapped 8-byte slot(s).
                                const uint64_t lo=slot>=7?slot-7:0;
                                const uint64_t hi=slot+(1u<<size);
                                for(uint64_t at=(lo+7)/8*8;at<hi;at+=8)
                                    slotReg[(size_t)(at/8)]=-1;
                            }else{
                                clearReg(rd); // partial load writes rd
                            }
                        }else if(opc==0){
                            slotClearAll(); // may alias a frame slot
                        }else{
                            clearReg(rd); // non-sp load writes rd
                        }
                        continue;
                    }
                    if(w==0xd503201fu)continue; // NOP
                    // LDR literal (GP): writes rt.
                    if((w&0x3f000000u)==0x18000000u){
                        clearReg(rd);
                        continue;
                    }
                    // Data-processing forms that write rd (or, for
                    // cmp/tst with S set and rd=31, nothing):
                    // add/sub imm, logical imm, movz/movk/movn,
                    // bitfield, extr, adr/adrp, add/sub shifted and
                    // extended register, logical shifted register,
                    // conditional select, madd/msub, 2-source DP.
                    const bool dpImm=
                        (w&0x1f800000u)==0x11000000u|| // add/sub imm
                        (w&0x1f800000u)==0x12000000u|| // logical imm
                        (w&0x1f800000u)==0x12800000u|| // mov wide
                        (w&0x1f800000u)==0x13000000u|| // bitfield
                        (w&0x1f800000u)==0x13800000u|| // extr
                        (w&0x1f000000u)==0x10000000u;  // adr/adrp
                    const bool dpReg=
                        (w&0x1f200000u)==0x0b000000u|| // add/sub shifted
                        (w&0x1fe00000u)==0x0b200000u|| // add/sub extended
                        (w&0x1f000000u)==0x0a000000u|| // logical shifted
                        (w&0x1fe00c00u)==0x1a800000u|| // csel family
                        (w&0x1f000000u)==0x1b000000u|| // madd/msub
                        (w&0x1fe00000u)==0x1ac00000u;  // 2-source DP
                    if(dpImm||dpReg){
                        const bool setsFlags=
                            ((w>>29)&1u)&&
                            ((w&0x1f800000u)==0x11000000u||
                             (w&0x1f800000u)==0x12000000u||
                             (w&0x1f200000u)==0x0b000000u||
                             (w&0x1fe00000u)==0x0b200000u||
                             (w&0x1f000000u)==0x0a000000u);
                        if(rd==31){
                            // cmp/tst write nothing; anything else
                            // with rd=31 touches sp.
                            if(!setsFlags)slotClearAll();
                        }else clearReg(rd);
                        continue;
                    }
                    slotClearAll(); // unmodelled: barrier
                }
            }
            // ---- Pair fusion + redundant widening (size-20261219b) --
            // Measured on the template .text (activity 56,832 B /
            // native 89,668 B, zlib-9 proxy for the pair): the
            // three transforms together remove 653/1,115
            // instructions for about -92/-170 B deflated.
            // (1) Store-pair fusion: str Xt,[sp,#k] beside
            // str Xu,[sp,#k+8] (either order, W form likewise at
            // scale 4) becomes one stp. The stack-slot codegen
            // spills argument/register runs slot by slot, so
            // adjacent pairs are the common case (519/913 sites).
            // Same values to the same frame-private addresses;
            // only the second instruction must not be an entry
            // point (a branch landing on it would lose its
            // store). The load mirror (ldp) measured negative
            // (+30/+37 B: the rarer encoding costs more than
            // the removed reload saves) and is not done.
            // (2) ldr Wt,[rn,#imm] ; sxtw Xt,Wt becomes ldrsw
            // (27/56 sites): identical addressing and result.
            // (3) MOV Wd,Wd (the UXTW zero-extension) right
            // after an instruction that already writes Wd in
            // 32-bit form: every W write zero-extends into Xd
            // (ARM ARM, register write semantics), so the
            // widening rewrites a value already there
            // (107/146 sites, mostly mov Wd,#imm ; mov Wd,Wd
            // on the i32 return path). The predecessor must be
            // the immediately preceding kept instruction, decode
            // by the whitelist below as a W write to the same
            // register, and the MOV must not be an entry point
            // (a branch landing on it arrives with the upper
            // half unproven). ADRP+ADD -> ADR was measured and
            // rejected in this round (+159/+238 B: the repeated
            // pair compresses better than a unique imm21), as
            // was cmp #0 + b.eq/ne -> cbz/cbnz (flag liveness
            // past the branch is not provable at this layer).
            {
                auto writesW=[&](uint32_t p,uint32_t rd)->bool{
                    if(p>>31)return false; // sf=1 writes X, not W
                    if((p&31u)!=rd||rd==31)return false;
                    // DP immediate (add/sub, logical, mov wide,
                    // bitfield, extr; ADR/ADRP excluded -- sf
                    // distinguishes, and its rd write is X-wide
                    // even in the sf=0 ADR form).
                    if((p&0x1f800000u)==0x11000000u||
                       (p&0x1f800000u)==0x12000000u||
                       (p&0x1f800000u)==0x12800000u||
                       (p&0x1f800000u)==0x13000000u||
                       (p&0x1f800000u)==0x13800000u)return true;
                    // DP register (add/sub shifted+extended,
                    // logical shifted, csel family, madd/msub,
                    // 2-source). cmp/tst carry rd=31, excluded
                    // above.
                    if((p&0x1f200000u)==0x0b000000u||
                       (p&0x1fe00000u)==0x0b200000u||
                       (p&0x1f000000u)==0x0a000000u||
                       (p&0x1fe00c00u)==0x1a800000u||
                       (p&0x1f000000u)==0x1b000000u||
                       (p&0x1fe00000u)==0x1ac00000u)return true;
                    // Unsigned-immediate loads, zero-extending
                    // forms only (size<3, opc=01: ldrb/h/w).
                    if((p&0x3f000000u)==0x39000000u){
                        const uint32_t size=p>>30,opc=(p>>22)&3u;
                        if(opc==1&&size<3)return true;
                        // Sign-extending W forms: ldrsb/ldrsh
                        // into W (opc=11, size 0/1).
                        if(opc==3&&size<2)return true;
                        return false;
                    }
                    // LDR literal W form (opc=00).
                    if((p&0x3f000000u)==0x18000000u&&(p>>30)==0)
                        return true;
                    return false;
                };
                uint32_t prevWord=0;
                bool havePrev=false;
                for(uint64_t off=0;off+4<=text.size();off+=4){
                    if(isPatch(off)||isRemoved(off)){
                        havePrev=false;
                        continue;
                    }
                    const uint32_t w=wordAt(off);
                    bool fused=false;
                    if(off+8<=text.size()&&
                       !isPatch(off+4)&&
                       !isRemoved(off+4)&&
                       !entryPoint(off+4)&&
                       !inAddendRange(off,off+8)){
                        const uint32_t b=wordAt(off+4);
                        // (1) stp fusion, X (scale 8) and W
                        // (scale 4) unsigned-immediate stores
                        // to adjacent frame slots.
                        for(int form=0;form<2&&!fused;form++){
                            const uint32_t size=form?2u:3u;
                            const uint32_t scale=form?4u:8u;
                            const uint32_t base=form?0x29000000u
                                                    :0xa9000000u;
                            auto isStrSp=[&](uint32_t x){
                                return (x&0x3f000000u)==0x39000000u&&
                                    (x>>30)==size&&
                                    ((x>>22)&3u)==0&&
                                    ((x>>5)&31u)==31u;
                            };
                            if(!isStrSp(w)||!isStrSp(b))continue;
                            const uint32_t offA=((w>>10)&0xfffu)*scale;
                            const uint32_t offB=((b>>10)&0xfffu)*scale;
                            const uint32_t lo=std::min(offA,offB);
                            if((offA>offB?offA-offB:offB-offA)!=scale)
                                continue;
                            // STP imm7 is SIGNED and scaled
                            // (ARM ARM: imm7 in -64..63, byte
                            // offset imm7*scale): the X form
                            // names lo<=504, the W form lo<=252.
                            // The old 4088/2044 bound (imm12
                            // thinking) fused e.g. the
                            // __aster_init closure slot at
                            // sp+512 into stp [sp,#-512], so the
                            // pair landed below SP and the
                            // following loads read uninitialized
                            // stack -- settings activity died at
                            // startup blr'ing 0 (device23,
                            // 2026-12-21). Past the imm7 range
                            // the two plain stores stay.
                            if(lo>(form?252u:504u))continue;
                            const uint32_t rt1=offB>offA?(w&31u)
                                                        :(b&31u);
                            const uint32_t rt2=offB>offA?(b&31u)
                                                        :(w&31u);
                            rewritten[off]=base|
                                (((lo/scale)&0x7fu)<<15)|
                                (rt2<<10)|(31u<<5)|rt1;
                            insertRemoved(off+4);
                            fused=true;
                        }
                        // (2) ldrsw fusion.
                        if(!fused&&
                           (w&0x3f000000u)==0x39000000u&&
                           (w>>30)==2&&((w>>22)&3u)==1){
                            const uint32_t rt=w&31u;
                            if(rt!=31&&
                               b==(0x93407c00u|(rt<<5)|rt)){
                                rewritten[off]=(w&~(3u<<22))|
                                    (2u<<22);
                                insertRemoved(off+4);
                                fused=true;
                            }
                        }
                    }
                    if(fused){
                        prevWord=rewritten[off];
                        havePrev=true;
                        off+=4; // second instruction consumed
                        continue;
                    }
                    // (3) Redundant MOV Wd,Wd.
                    if(havePrev&&!entryPoint(off)&&
                       !inAddendRange(off,off+4)&&
                       (w&0xffe0ffe0u)==0x2a0003e0u&&
                       ((w>>16)&31u)==(w&31u)&&
                       writesW(prevWord,w&31u)){
                        insertRemoved(off);
                        havePrev=false;
                        continue;
                    }
                    prevWord=w;
                    havePrev=true;
                }
            }
        }
        for(uint64_t off:spec.removableNops){
            if(off%4||off+4>text.size()||wordAt(off)!=0xd503201fu)
                throw Error("NOP compaction: removable site at .text offset "+
                    std::to_string(off)+" is not a NOP; refusing to compact");
            // A weak NOP inside a folded duplicate is already gone
            // with the whole body; that is the one legitimate
            // duplicate, every other still fails closed.
            if(isRemoved(off))continue;
            insertRemoved(off);
        }
        for(size_t wi=0;wi<nWords;++wi)
            if(removedBmp[wi]&&patchBmp[wi])
                throw Error("NOP compaction: removable site at .text offset "+
                    std::to_string(wi*4)+" carries a relocation; refusing to compact");
        if(removedCount>0){
            // f(old) = new offset of the instruction at old (a
            // branch to a removed NOP lands on the next kept
            // instruction, which is where execution would have
            // fallen through to anyway). Prefix counts over
            // the bitmap (perf-energy7-joint) replace the
            // per-branch binary search over the sorted set;
            // non-word offsets keep the sorted-set answer.
            std::vector<uint32_t> removedPrefix(nWords+1,0);
            for(size_t i=0;i<nWords;++i)
                removedPrefix[i+1]=removedPrefix[i]+removedBmp[i];
            auto remap=[&](uint64_t old)->uint64_t{
                // Removed offsets are word offsets; the count
                // strictly below old is the prefix at
                // ceil(old/4) for non-word old, old/4 else.
                size_t idx=(size_t)(old/4)+(old%4?1:0);
                if(idx>nWords)idx=nWords;
                return old-4ull*removedPrefix[idx];
            };
            // An addend into a defined text symbol must not reach
            // past a removed instruction: resolution computes
            // newSymbol+addend, which would land 4 bytes late per
            // removal inside the span.
            std::map<std::string,std::pair<uint64_t,uint64_t>> textDefs;
            for(const auto& e:spec.exports)textDefs[e.name]={e.offset,e.size};
            for(const auto& e:spec.hiddenFuncs)textDefs[e.name]={e.offset,e.size};
            auto checkAddend=[&](const std::string& sym,int64_t addend){
                if(addend==0)return;
                auto it=textDefs.find(sym);
                if(it==textDefs.end())return;
                const uint64_t lo=it->second.first;
                const int64_t target=(int64_t)lo+addend;
                if(target<0)return;
                const size_t rLo=lo/4<nWords?(size_t)(lo/4):nWords;
                const size_t rHi=(uint64_t)target/4+(target%4?1:0)<nWords
                    ?(size_t)((uint64_t)target/4+(target%4?1:0)):nWords;
                if(rHi>rLo&&removedPrefix[rHi]>removedPrefix[rLo])
                    throw Error("NOP compaction: relocation addend into '"+
                        sym+"' reaches past a removed instruction; refusing to compact");
            };
            for(const auto& r:pending)checkAddend(r.symbol,r.addend);
            for(const auto& r:spec.dataRelocs)checkAddend(r.symbol,r.addend);
            auto signExtend=[&](uint32_t v,int bits)->int64_t{
                const uint32_t sign=1u<<(bits-1);
                return int64_t(int32_t((v^sign)-sign));
            };
            std::vector<uint8_t> compacted;
            compacted.reserve(text.size()-4*removedCount);
            for(uint64_t off=0;off<text.size();off+=4){
                if(isRemoved(off))continue;
                uint32_t w=wordAt(off);
                auto rw=rewritten.find(off);
                if(rw!=rewritten.end())w=rw->second;
                if(!isPatch(off)){
                    // Decode every PC-relative form (AArch64
                    // encoding, ARM ARM C4): the immediate is
                    // recomputed from the remapped target.
                    int64_t target=-1; int immBits=0; int immShift=0;
                    bool isAdr=false;
                    if((w>>26)==0x05||(w>>26)==0x25){          // B / BL
                        target=(int64_t)off+signExtend(w&0x3ffffffu,26)*4;
                        immBits=26; immShift=0;
                    }else if((w>>24)==0x54&&!(w&0x10u)){       // B.cond
                        target=(int64_t)off+signExtend((w>>5)&0x7ffffu,19)*4;
                        immBits=19; immShift=5;
                    }else if(((w>>24)&0x7eu)==0x34){           // CBZ/CBNZ
                        target=(int64_t)off+signExtend((w>>5)&0x7ffffu,19)*4;
                        immBits=19; immShift=5;
                    }else if(((w>>24)&0x7eu)==0x36){           // TBZ/TBNZ
                        target=(int64_t)off+signExtend((w>>5)&0x3fffu,14)*4;
                        immBits=14; immShift=5;
                    }else if((w&0x1f000000u)==0x10000000u){    // ADR/ADRP
                        if(w&0x80000000u)
                            throw Error("NOP compaction: bare ADRP at .text offset "+
                                std::to_string(off)+" carries no relocation; refusing to compact");
                        const uint32_t imm21=((w>>5)&0x7ffffu)<<2|((w>>29)&0x3u);
                        target=(int64_t)off+signExtend(imm21,21);
                        isAdr=true;
                    }else if(((w>>24)&0x3fu)==0x18||((w>>24)&0x3fu)==0x1c){
                        // LDR literal (GP/SIMD/PRFM)
                        target=(int64_t)off+signExtend((w>>5)&0x7ffffu,19)*4;
                        immBits=19; immShift=5;
                    }
                    if(target>=0){
                        if(target>(int64_t)text.size()||(!isAdr&&target%4))
                            throw Error("NOP compaction: PC-relative target at .text offset "+
                                std::to_string(off)+" (word "+
                                std::to_string(w)+", target "+
                                std::to_string(target)+
                                ") leaves .text; refusing to compact");
                        const int64_t delta=(int64_t)remap((uint64_t)target)-
                                            (int64_t)remap(off);
                        if(isAdr){
                            if(delta<-(1ll<<20)||delta>=(1ll<<20))
                                throw Error("NOP compaction: ADR at .text offset "+
                                    std::to_string(off)+" out of range after compaction");
                            const uint32_t imm21=(uint32_t)delta;
                            w=(w&0x9f00001fu)|((imm21&0x3u)<<29)|
                              (((imm21>>2)&0x7ffffu)<<5);
                        }else{
                            if(delta%4)
                                throw Error("NOP compaction: branch at .text offset "+
                                    std::to_string(off)+" misaligned after compaction");
                            const int64_t imm=delta/4;
                            const int64_t lim=1ll<<(immBits-1);
                            if(imm<-lim||imm>=lim)
                                throw Error("NOP compaction: branch at .text offset "+
                                    std::to_string(off)+" out of range after compaction");
                            const uint32_t mask=((1u<<immBits)-1u)<<immShift;
                            w=(w&~mask)|((uint32_t)imm<<immShift&mask);
                        }
                    }
                }
                for(int k=0;k<4;++k)compacted.push_back(uint8_t(w>>(k*8)));
            }
            text.swap(compacted);
            for(auto& r:pending)r.patch=remap(r.patch);
            for(uint64_t off:relaxAdrps)compactedRelaxPatches.insert(remap(off));
            auto remapExport=[&](SoExport& e){
                const uint64_t end=e.offset+e.size;
                e.offset=remap(e.offset);
                e.size=remap(end)-e.offset;
            };
            for(auto& e:spec.exports)remapExport(e);
            for(auto& e:spec.hiddenFuncs)remapExport(e);
            // Folded duplicates remap to a zero-size entry past
            // their removed body; repoint them at the canonical
            // body so every later name lookup (symbol vaddr,
            // symtab) resolves to the code that actually ships.
            if(!foldedTo.empty()){
                std::map<std::string,const SoExport*> byName;
                for(const auto& e:spec.hiddenFuncs)byName[e.name]=&e;
                for(auto& e:spec.hiddenFuncs){
                    auto it=foldedTo.find(e.name);
                    if(it==foldedTo.end())continue;
                    auto cit=byName.find(it->second);
                    if(cit==byName.end())
                        throw Error("identical-code folding: canonical '"+
                            it->second+"' for '"+e.name+
                            "' vanished during compaction");
                    e.offset=cit->second->offset;
                    e.size=cit->second->size;
                }
            }
            if(spec.initOffset>=0)spec.initOffset=(int64_t)remap((uint64_t)spec.initOffset);
            compactedCount=removedCount;
        }
    }

    // ---- Anti-tamper equivalent encoding (2026-12-19) ----
    // Formal packages rewrite a whitelist of instructions to
    // architecturally equivalent encodings (ARM ARM, A64 base
    // instructions; every form below was checked against
    // aarch64-linux-gnu-as/objdump output): scaled unsigned-
    // immediate stores become unscaled stores (STUR family,
    // same address, same value, no writeback either way;
    // non-SP bases only -- frame-slot stores are the most
    // repetitive pattern in the image and converting them
    // measured +52/+82 B deflated on the template, against
    // the non-SP subset's smaller cost), register MOV (ORR
    // Rd,XZR,Rm) becomes ADD Rd,Rm,#0 (EOR Rd,Rm,XZR where
    // a register field is 31), RET becomes BR (same target
    // register; only the return-predictor hint goes),
    // signed-offset STP/LDP become STNP/LDNP (the
    // non-temporal hint pair, same slots), and MOVZ Wd,#imm
    // becomes MOVZ Xd,#imm (both zero-extend the immediate
    // into Xd; the X form is also the deflate offset that
    // pays for the rest of the encoding, -68/-132 B zlib
    // proxy on the template). All rewrites are same-size
    // and flag-preserving. They run after NOP compaction so
    // the peepholes above still match the canonical scaled
    // forms, and never touch a relocation patch site.
    // Forms are uniform (not per site): per-site
    // diversification destroys the repeated instruction
    // patterns deflate relies on and measured +1.7 KB on
    // the template, while uniform forms are deflate-neutral
    // to negative. RET is deliberately not rewritten to BR:
    // the two differ beyond the return-predictor hint -- a
    // BR into a BTI-guarded caller page (the framework code
    // ANativeActivity_onCreate returns into) faults with
    // SIGILL where RET is exempt, measured on the phone
    // 2026-12-19 (native carrier died at load, activity
    // carrier survived; removing only this rewrite revived
    // it).
    if(spec.antiTamperEnabled){
        std::vector<uint8_t> patchBmp(text.size()/4,0);
        for(const auto& r:pending)
            if(r.patch%4==0&&r.patch/4<patchBmp.size())
                patchBmp[(size_t)(r.patch/4)]=1;
        const uint64_t movForm=0; // ADD form (measured cheapest)
        size_t stur=0,mov=0,pair=0,movz=0;
        for(uint64_t off=0;off+4<=text.size();off+=4){
            if(patchBmp[(size_t)(off/4)])continue;
            uint32_t w;
            std::memcpy(&w,text.data()+(size_t)off,4);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
            w=__builtin_bswap32(w);
#endif
            uint32_t nw=w;
            // Scaled store -> unscaled store. Bases are the
            // unsigned-immediate store encodings (opc=00);
            // the unscaled form keeps size/V/opc, moves the
            // byte offset into imm9 and zeroes bits 25:24 and
            // 11:10. Only offsets imm9 can name (<=255) move.
            static const struct{uint32_t base;uint32_t scale;} kStores[]={
                {0xf9000000u,8},{0xb9000000u,4},{0x39000000u,1},
                {0x79000000u,2},{0xbd000000u,4},{0xfd000000u,8}};
            for(const auto& s:kStores){
                if((w&0xffc00000u)==s.base){
                    const uint32_t byteOff=((w>>10)&0xfffu)*s.scale;
                    if(byteOff<=255&&((w>>5)&31u)!=31u)
                        nw=(w&0xfcc00000u)|(byteOff<<12)|(w&0x3ffu);
                    break;
                }
            }
            if(nw!=w)++stur;
            else if(((w&0xffe0ffe0u)==0xaa0003e0u||
                    (w&0xffe0ffe0u)==0x2a0003e0u)){
                // MOV (X|W)d,(X|W)m. ADD/SUB immediate forms
                // read/write SP when a register field is 31,
                // where ORR reads/writes XZR, so those forms
                // require both fields != 31; the EOR form is
                // exact for every field value.
                const bool sf=(w>>31)!=0;
                const uint32_t rm=(w>>16)&31u,rd=w&31u;
                if(movForm==0&&rm!=31&&rd!=31)
                    nw=(sf?0x91000000u:0x11000000u)|(rm<<5)|rd;
                else if(movForm==2&&rm!=31&&rd!=31)
                    nw=(sf?0xd1000000u:0x51000000u)|(rm<<5)|rd;
                else
                    nw=(sf?0xca1f0000u:0x4a1f0000u)|(rm<<5)|rd;
                ++mov;
            }else if(((w&0xffc00000u)==0xa9000000u||
                     (w&0xffc00000u)==0xa9400000u||
                     (w&0xffc00000u)==0x29000000u||
                     (w&0xffc00000u)==0x29400000u||
                     (w&0xffc00000u)==0x6d000000u||
                     (w&0xffc00000u)==0x6d400000u||
                     (w&0xffc00000u)==0x2d000000u||
                     (w&0xffc00000u)==0x2d400000u||
                     (w&0xffc00000u)==0xad000000u||
                     (w&0xffc00000u)==0xad400000u)){
                nw=w&~0x01000000u; // STP/LDP -> STNP/LDNP
                ++pair;
            }
            if(nw==w&&(w&0xffe00000u)==0x52800000u){
                // MOVZ Wd,#imm zero-extends into Xd, exactly
                // what MOVZ Xd,#imm writes.
                nw=w|(1u<<31);
                ++movz;
            }
            if(nw!=w)
                for(int k=0;k<4;++k)
                    text[(size_t)off+k]=uint8_t(nw>>(k*8));
        }
        if(antiReport){
            antiReport->sturSites=stur;
            antiReport->movSites=mov;
            antiReport->pairSites=pair;
            antiReport->movzSites=movz;
            antiReport->equivSites=stur+mov+pair+movz;
        }
    }

    // ---- .dynstr / .dynsym naming ------------------------------------------------------------
    // Data packing (2026-12-16): suffix sharing -- a name that
    // already occurs in the pool ending at a NUL (exact repeat,
    // or the tail of a longer name, e.g. "_nativeRegister"
    // peer entries, ".so" needed names) reuses that offset
    // instead of appending a second copy, the same merge GNU
    // ld applies to string tables. The scan is bounded to
    // pools under 64 KiB (release packages are ~2 KiB); a
    // whole-library export-all pool past that appends as
    // before, so link time stays linear where it matters.
    std::string dynstr(1,'\0');
    auto addDynStr=[&](const std::string& s)->uint32_t{
        if(s.size()>=2&&dynstr.size()<65536){
            size_t at=0;
            while((at=dynstr.find(s,at))!=std::string::npos){
                if(at+s.size()<dynstr.size()&&dynstr[at+s.size()]=='\0')
                    return (uint32_t)at;
                at++;
            }
        }
        uint32_t o=(uint32_t)dynstr.size();dynstr+=s;dynstr.push_back('\0');return o;
    };
    std::vector<uint32_t> expName(nExp),glName(nDef),tlsName(nTls),ifName(nIF),ioName(nIO),itName(nIT);
    for(size_t i=0;i<nExp;++i)expName[i]=addDynStr(spec.exports[i].name);
    for(size_t i=0;i<nDef;++i)if(globalExported[i])glName[i]=addDynStr(globals[i].name);
    for(size_t i=0;i<nTls;++i)if(tlsExported[i])tlsName[i]=addDynStr(tlsDynName[i]);
    for(size_t i=0;i<nIF;++i)ifName[i]=addDynStr(spec.importFuncs[i]);
    for(size_t i=0;i<nIO;++i)ioName[i]=addDynStr(spec.importObjects[i]);
    for(size_t i=0;i<nIT;++i)itName[i]=addDynStr(spec.importTlsObjects[i]);
    const uint32_t sonameOff=spec.soname.empty()?0:addDynStr(spec.soname);
    std::vector<uint32_t> neededOff;for(const auto& n:spec.needed)neededOff.push_back(addDynStr(n));
    // v0.23.51-dev: symbol-versioning string pool. The default version name and the libc
    // version requirement live in .dynstr so VERDEF/VERNEED can name them.
    // v0.23.51-dev: the BASE version name. ld names a library's BASE verdef after its
    // soname (or, when `-soname` is absent, after the output file's basename — both
    // shapes checked against gcc); a DT_SONAME is optional here, so fall back the
    // same way.
    std::string baseName=!spec.soname.empty()?spec.soname:std::string(path);
    if(spec.soname.empty()){if(size_t slash=baseName.find_last_of('/');slash!=std::string::npos)baseName=baseName.substr(slash+1);}
    const uint32_t verBaseStr=compact?0:addDynStr(baseName);
    const uint32_t verAsterStr=compact?0:addDynStr("aster");
    const uint32_t verLibcStr=compact?0:addDynStr("libc.so.6");
    const uint32_t verGlibcStr=compact?0:addDynStr("GLIBC_2.17");
    auto elfHash=[&](const char* q)->uint32_t{uint32_t h=0,g;for(;*q;++q){h=(h<<4)+((uint32_t)(unsigned char)*q);if((g=h&0xf0000000u))h^=g>>24;h&=~g;}return h;};

    // ---- section names and indices -----------------------------------------------------------
    std::vector<std::string> shnames(1,std::string());
    auto addSec=[&](const char* n){shnames.push_back(n);return (uint16_t)(shnames.size()-1);};
    const uint16_t S_TEXT=addSec(".text"),S_PLT=addSec(".plt"),S_DYNSYM=addSec(".dynsym"),S_DYNSTR=addSec(".dynstr"),
        S_HASH=compact?0:addSec(".hash"),S_RELADYN=addSec(".rela.dyn"),
        S_RELAPLT=compact?0:addSec(".rela.plt");  // compact: JUMP_SLOTs ride the APS2 stream, no .rela.plt section
    const uint16_t S_RODATA=spec.rodata.empty()?0:addSec(".rodata");
    const uint16_t S_DATA=addSec(".data"),S_GOTPLT=compact?0:addSec(".got.plt"),S_GOT=addSec(".got"),S_DYNAMIC=addSec(".dynamic"),S_BSS=addSec(".bss");  // compact: .got covers the PLT slots too
    uint16_t S_INITARR=0;if(hasInit)S_INITARR=addSec(".init_array");
    const uint16_t S_GNUHASH=addSec(".gnu.hash");
    const uint16_t S_SYMTAB=spec.stripSymtab?0:addSec(".symtab"),S_STRTAB=spec.stripSymtab?0:addSec(".strtab"),S_SHSTR=addSec(".shstrtab");
    // Last, so that adding it moves no other index.
    const uint16_t S_DEBUGLINE=hasDebugLine?addSec(".debug_line"):0;
    // v0.23.32-dev: .debug_info and its table, after .debug_line for the same
    // reason: the sections that existed before keep the indices they had.
    const bool hasDebugInfo=!spec.debugInfo.empty();
    const uint16_t S_DEBUGABBREV=hasDebugInfo?addSec(".debug_abbrev"):0;
    const uint16_t S_DEBUGINFO=hasDebugInfo?addSec(".debug_info"):0;
    // v0.23.33-dev: the unwind table, last for the same reason — and the first
    // sections here a running program reads, so it gets a PT_LOAD of its own.
    const bool hasEhFrame=!spec.ehFrame.empty();
    const uint16_t S_EHFRAME=hasEhFrame?addSec(".eh_frame"):0;
    const uint16_t S_EHFRAMEHDR=hasEhFrame?addSec(".eh_frame_hdr"):0;
    // v0.23.51-dev: the three GNU version sections, appended so no earlier index moves.
    const uint16_t S_GNUVERSION=compact?0:addSec(".gnu.version"),S_GNUVERSIOND=compact?0:addSec(".gnu.version_d"),S_GNUVERSIONR=compact?0:addSec(".gnu.version_r");
    // v0.23.52-dev: the thread-local sections, after them for the same reason —
    // every index above keeps the value it had.
    const uint16_t S_TDATA=hasTdata?addSec(".tdata"):0,S_TBSS=hasTbss?addSec(".tbss"):0;
    const uint16_t shnum=(uint16_t)shnames.size();
    std::string shstr(1,'\0');std::vector<uint32_t> shNameOff(shnum,0);
    for(uint16_t i=1;i<shnum;++i){
        // Suffix sharing as in .dynstr above (".dynsym" tail
        // ".symtab" is not present, but ".rela.dyn"/".dyn"
        // style tails and exact repeats fold).
        const std::string& s=shnames[i];uint32_t off=0;bool shared=false;
        if(s.size()>=2){size_t at=0;
            while((at=shstr.find(s,at))!=std::string::npos){
                if(at+s.size()<shstr.size()&&shstr[at+s.size()]=='\0'){
                    off=(uint32_t)at;shared=true;break;}
                at++;
            }}
        if(!shared){off=(uint32_t)shstr.size();shstr+=s;shstr.push_back('\0');}
        shNameOff[i]=off;
    }

    // ---- fixed layout (link-time vaddr == file offset, load base 0) ---------------------------
    // Compact: .text starts right after ehdr+phdrs (the first
    // PT_LOAD is RX from offset 0, the shape ld emits); the
    // historical layout page-aligns .text, wasting most of the
    // first page. phnum must be known before textOff, so it is
    // computed here and reused for the header below.
    const uint16_t phnum=(uint16_t)((compact?4:(spec.rodata.empty()?4:5))+(hasEhFrame?2:0)+(hasTls?1:0));
    const uint64_t textOff=compact?alignUp(sizeof(Ehdr)+uint64_t(phnum)*sizeof(Phdr),16):pageSize;
    const uint64_t textVaddr=textOff,textEnd=textOff+text.size();
    const uint64_t pltOff=alignUp(textEnd,16),pltSize=16*nIF;
    const uint64_t nsym=1+nExp+nDefExp+nTlsExp+nDynImp;
    const uint64_t dynsymOff=alignUp(pltOff+pltSize,8),dynsymSize=nsym*sizeof(Sym);
    const uint64_t dynstrOff=dynsymOff+dynsymSize,dynstrSize=dynstr.size();
    const uint32_t nchain=(uint32_t)nsym,nbucket=nchain<3?3u:nchain;
    const uint64_t hashOff=alignUp(dynstrOff+dynstrSize,4),hashSize=compact?0:(2+uint64_t(nbucket)+uint64_t(nchain))*4;
    // Defined symbols are bucket-sorted in .dynsym; undefined imports follow them.
    const uint64_t gnuHashOff=alignUp(hashOff+hashSize,8);
    const uint64_t gnuHashSize=16+8*uint64_t(gnuBloomCount)+4*uint64_t(gnuBucketCount)+4*uint64_t(gnuDefs.size());
    // P5c: address-valued .data fields. A defined target becomes a
    // RELATIVE entry (counted in DT_RELACOUNT, file bytes carry the
    // link-time address); an import becomes an ABS64 entry after the
    // RELATIVE run, like the GLOB_DATs.
    std::set<std::string> definedNames;
    for(const auto& e:spec.exports)definedNames.insert(e.name);
    for(const auto& e:spec.hiddenFuncs)definedNames.insert(e.name);
    for(const auto& g:globals)definedNames.insert(g.name);
    uint64_t nDataRelDefined=0,nDataRelImport=0;
    for(const auto& r:spec.dataRelocs)
        (definedNames.count(r.symbol)?nDataRelDefined:nDataRelImport)++;
    const uint64_t nRel=1+nGotGlobals+nGotFunc+(hasInit?1u:0u)+nDataRelDefined;  // R_AARCH64_RELATIVE entries come first
    // P5 device rounds 1-3: + one TLSDESC descriptor relocation per
    // thread-local. They go last: DT_RELACOUNT below counts the run of
    // RELATIVE entries the loader may apply in one pass, and that only
    // holds while nothing else is interleaved.
    const uint64_t nRelaDyn=nRel+nIO+nTls+nIT+nDataRelImport;  // + one R_AARCH64_GLOB_DAT per data import, one TLSDESC per thread-local import
    const uint64_t relaDynOff=alignUp(gnuHashOff+gnuHashSize,8),relaDynSize=nRelaDyn*sizeof(Rela);
    // Compact (size-next): the relocation tables ship APS2-packed
    // (DT_ANDROID_RELA, bionic packed relocations, API 23+;
    // minSdk is 26) inside the plain tables' reservation, JUMP_SLOTs
    // included, so no DT_JMPREL family is needed. The reservation
    // keeps every later address identical to the plain layout; the
    // tail past the packed stream is zero fill, which deflate
    // removes. 64 B of slack covers the packed header on a
    // relocation table too small for the per-entry saving to.
    const uint64_t relaPltOff=alignUp(relaDynOff+relaDynSize,8),
        relaPltSize=uint64_t(nIF)*sizeof(Rela)+(compact?64:0);
    uint64_t seg0End=relaPltOff+relaPltSize;
    // v0.23.51-dev: the three GNU version sections ride in the read-only PT_LOAD right
    // after .rela.plt, so no earlier offset or vaddr moves. .gnu.version is one 2-byte
    // index per .dynsym entry; .gnu.version_d declares the BASE and the default "aster"
    // version; .gnu.version_r declares the libc.so.6 / GLIBC_2.17 need.
    const uint64_t gnuVersionOff=seg0End;
    // .gnu.version itself is sized once the .dynsym order is known (below); the two
    // version tables have fixed layouts (56 / 32 bytes). Reserve the offsets now.
    const uint64_t gnuVersionSize=compact?0:nsym*2;
    const uint64_t verDefOff=alignUp(gnuVersionOff+gnuVersionSize,8);
    const uint64_t verDefSize=compact?0:56;                          // two (Elf64_Verdef(20) + Elf64_Verdaux(8)) records
    const uint64_t verNeedOff=alignUp(verDefOff+verDefSize,8);
    const uint64_t verNeedSize=compact?0:32;                         // Elf64_Verneed(16) + Elf64_Vernaux(16)
    seg0End=verNeedOff+verNeedSize;
    // Compact: .rodata rides in the executable PT_LOAD right
    // after the relocation tables (ld's shape); the writable
    // segment still starts on a fresh page (W^X).
    const uint64_t rodataVaddr=compact?alignUp(seg0End,std::max<uint64_t>(16,spec.rodataAlign)):alignUp(seg0End,pageSize),rodataSize=spec.rodata.size();
    const uint64_t seg0FileEnd=compact?rodataVaddr+rodataSize:seg0End;
    const uint64_t dataVaddr=alignUp(rodataVaddr+rodataSize,pageSize),dataSize=spec.data.size();
    // Dedicated page boundary between ordinary writable globals and loader-relocated data.
    // This prevents page-granular RELRO from changing .data permissions.
    const uint64_t relroVaddr=alignUp(dataVaddr+dataSize,pageSize);
    const uint64_t initArrVaddr=relroVaddr,initArrSize=hasInit?8:0;
    const uint64_t gotPltVaddr=initArrVaddr+initArrSize,gotPltSize=8*(3+nIF);
    // P5 device rounds 1-3: one 16-byte TLSDESC descriptor pair per
    // thread-local, after every other GOT slot, so no existing slot
    // moves. The loader fills {resolver, arg}.
    const uint64_t gotVaddr=gotPltVaddr+gotPltSize,gotSize=8*(nGotGlobals+nIO+nGotFunc+2*nTls+2*nIT);
    const uint64_t dynOff=alignUp(gotVaddr+gotSize,8);

    // ---- .dynamic ----------------------------------------------------------------------------
    std::vector<Elf64Dyn> dyn;
    for(uint32_t o:neededOff)dyn.push_back({1,(uint64_t)o});
    if(!spec.soname.empty())dyn.push_back({14,(uint64_t)sonameOff});
    if(!compact)dyn.push_back({4,hashOff});                 // DT_HASH (compact: DT_GNU_HASH alone)
    dyn.push_back({0x6ffffef5,gnuHashOff});                  // DT_GNU_HASH
    dyn.push_back({5,dynstrOff});
    dyn.push_back({6,dynsymOff});
    dyn.push_back({10,dynstrSize});
    dyn.push_back({11,sizeof(Sym)});
    if(compact){
        // APS2 packed relocations (size is patched in once the
        // stream is encoded, below): DT_ANDROID_RELA/RELASZ are
        // the bionic tags (0x60000011/0x60000012, checked against
        // ld.lld --pack-dyn-relocs=android output). JUMP_SLOTs
        // ride in the packed table and bionic applies them at
        // load like any other relocation, so the DT_JMPREL
        // family goes; BIND_NOW stays, as before.
        dyn.push_back({0x60000011,relaDynOff});            // DT_ANDROID_RELA
        dyn.push_back({0x60000012,0});                     // DT_ANDROID_RELASZ
        dyn.push_back({9,sizeof(Rela)});                   // DT_RELAENT
        if(nIF>0){
            dyn.push_back({24,0});                         // DT_BIND_NOW
            dyn.push_back({30,0x8});                       // DT_FLAGS
        }
    }else{
        dyn.push_back({7,relaDynOff});
        dyn.push_back({8,relaDynSize});
        dyn.push_back({9,sizeof(Rela)});
        dyn.push_back({1879048185,(uint64_t)nRel});        // DT_RELACOUNT
        if(nIF>0){
            dyn.push_back({23,relaPltOff});                // DT_JMPREL
            dyn.push_back({2,relaPltSize});                // DT_PLTRELSZ
            dyn.push_back({20,7});                         // DT_PLTREL
            dyn.push_back({3,gotPltVaddr});                // DT_PLTGOT
            dyn.push_back({24,0});                         // DT_BIND_NOW
            dyn.push_back({30,0x8});                       // DT_FLAGS
        }
    }
    if(hasInit){dyn.push_back({25,initArrVaddr});dyn.push_back({27,initArrSize});}
    if(!compact){
    dyn.push_back({0x6ffffffc,(uint64_t)verDefOff});   // DT_VERDEF -> .gnu.version_d
    dyn.push_back({0x6ffffffd,2});                     // DT_VERDEFNUM (BASE + "aster")
    }
    // v0.23.77-dev (audit A-16): a VERNEED must name an object this one really
    // depends on. The section below declares libc.so.6 / GLIBC_2.17, but no
    // symbol here takes that version index (imports are unversioned on purpose,
    // see the notes above) and a cross-.so chain has no libc among its
    // DT_NEEDED entries — bionic then refuses the whole library. Register the
    // tags only when libc.so.6 is genuinely one of the dependencies.
    bool needsLibcVerneed=false;
    for(const auto& n:spec.needed)if(n=="libc.so.6")needsLibcVerneed=true;
    if(needsLibcVerneed&&!compact){
        dyn.push_back({0x6ffffffe,(uint64_t)verNeedOff});  // DT_VERNEED -> .gnu.version_r
        dyn.push_back({0x6fffffff,1});                     // DT_VERNEEDNUM
    }
    if(!compact)dyn.push_back({0x6ffffff0,(uint64_t)gnuVersionOff}); // DT_VERSYM -> .gnu.version
    dyn.push_back({0,0});
    const uint64_t dynSize=dyn.size()*sizeof(Elf64Dyn);
    const uint64_t seg1End=dynOff+dynSize;
    const uint64_t relroEnd=alignUp(seg1End,pageSize);
    // v0.23.52-dev: the thread-local block is outside RELRO because .tdata is
    // SHF_WRITE — a running thread writes its own copy. It goes directly after
    // the RELRO page, before .bss: the file's writable PT_LOAD must not stretch
    // across a zero-filled .bss to reach it, which would write the .bss out as
    // padding and make the file grow with it. Order: RELRO | .tdata | .tbss | .bss.
    const uint64_t tdataVaddr=hasTls?alignUp(relroEnd,spec.tlsAlign):0,tdataSize=spec.tls.size();
    const uint64_t tbssVaddr=hasTls?alignUp(tdataVaddr+tdataSize,spec.tlsAlign):0;
    const uint64_t tlsMemEnd=hasTbss?tbssVaddr+spec.tbssSize:(hasTls?tdataVaddr+tdataSize:relroEnd);
    const uint64_t bssVaddr=hasTls?alignUp(tlsMemEnd,8):relroEnd;
    const uint64_t bssMemEnd=bssVaddr+spec.bssSize;
    const uint64_t dataMemEnd=hasTls?(spec.bssSize>0?bssMemEnd:tlsMemEnd):bssMemEnd;

    // Mapping text (2026-12-19): original (pre-transform
    // merged image) vs final (shipped .so, post-compaction)
    // section-relative offsets for every defined function and
    // global, in both modes -- debug packages keep the plain
    // encoding but still ship the map for crash localisation.
    // A crash PC minus the load base minus the .text vaddr
    // below lands in exactly one function line (folded
    // duplicates share their canonical line's range).
    if(spec.mappingRequested&&antiReport){
        std::string m;
        auto hex=[&](uint64_t v){
            char buf[32];
            std::snprintf(buf,sizeof(buf),"%llx",
                          (unsigned long long)v);
            return std::string(buf);
        };
        m+="# aster mapping v1\n";
        m+=std::string("mode ")+
            (spec.mappingFormal?"release":"debug")+"\n";
        m+=std::string("anti-tamper ")+
            (spec.antiTamperEnabled?"on":"off")+"\n";
        m+="seed "+hex(spec.antiTamperSeed)+"\n";
        m+="soname "+spec.soname+"\n";
        m+="section .text vaddr="+hex(textVaddr)+
           " size="+hex(text.size())+"\n";
        m+="section .rodata vaddr="+hex(rodataVaddr)+
           " size="+hex(rodataSize)+"\n";
        m+="section .data vaddr="+hex(dataVaddr)+
           " size="+hex(dataSize)+"\n";
        m+="section .bss vaddr="+hex(bssVaddr)+
           " size="+hex(spec.bssSize)+"\n";
        m+="counts equiv="+std::to_string(antiReport->equivSites)+
           " stur="+std::to_string(antiReport->sturSites)+
           " mov="+std::to_string(antiReport->movSites)+
           " pair="+std::to_string(antiReport->pairSites)+
           " movz="+std::to_string(antiReport->movzSites)+
           " xor="+std::to_string(spec.antiXorSites)+
           " layout-moved="+std::to_string(spec.antiLayoutMoved)+
           " data-moved="+std::to_string(spec.antiDataMoved)+"\n";
        std::vector<const SoExport*> funcs;
        for(const auto& e:spec.exports)funcs.push_back(&e);
        for(const auto& e:spec.hiddenFuncs)funcs.push_back(&e);
        std::sort(funcs.begin(),funcs.end(),
                  [](const SoExport* a,const SoExport* b){
                      if(a->offset!=b->offset)
                          return a->offset<b->offset;
                      return a->name<b->name;
                  });
        for(const SoExport* e:funcs){
            uint64_t orig=e->offset;
            auto it=spec.mappingOriginal.find(e->name);
            if(it!=spec.mappingOriginal.end()&&it->second.first==0)
                orig=it->second.second;
            m+="function "+e->name+" final="+hex(e->offset)+
               " size="+hex(e->size)+
               " original="+hex(orig)+"\n";
        }
        std::vector<const ObjectLayout::GlobalDef*> globs;
        for(const auto& g:spec.globals)globs.push_back(&g);
        std::sort(globs.begin(),globs.end(),
                  [](const ObjectLayout::GlobalDef* a,
                     const ObjectLayout::GlobalDef* b){
                      if(a->kind!=b->kind)return a->kind<b->kind;
                      if(a->offset!=b->offset)
                          return a->offset<b->offset;
                      return a->name<b->name;
                  });
        for(const ObjectLayout::GlobalDef* g:globs){
            uint64_t orig=g->offset;
            auto it=spec.mappingOriginal.find(g->name);
            if(it!=spec.mappingOriginal.end()&&
               it->second.first==g->kind)
                orig=it->second.second;
            m+="global "+g->name+" kind="+
               std::to_string(g->kind)+
               " final="+hex(g->offset)+
               " size="+hex(g->size)+
               " original="+hex(orig)+"\n";
        }
        antiReport->mapping=std::move(m);
    }

    // ---- .got.plt / .got and the dynamic relocations -----------------------------------------
    std::vector<uint8_t> gotPlt((size_t)gotPltSize,0),got((size_t)gotSize,0);
    std::vector<Rela> relas,relasPlt;
    auto put64=[&](std::vector<uint8_t>& v,size_t off,uint64_t x){for(int k=0;k<8;++k)v[off+(size_t)k]=uint8_t(x>>(k*8));};
    put64(gotPlt,0,dynOff);                                 // GOT[0] = &_DYNAMIC
    {Rela r{};r.offset=gotPltVaddr;r.info=1027;r.addend=(int64_t)dynOff;relas.push_back(r);}
    std::map<std::string,uint64_t> gatAddr;
    // Slot order is the historical one (defined globals, imports,
    // address-taken functions, TLS descriptors) with relaxed
    // definitions simply absent, so a non-relaxed link is
    // byte-identical to before.
    size_t gotSlot=0;
    for(size_t i=0;i<nDef;++i){
        if(relaxNames.count(globals[i].name))continue;
        const uint64_t v=globals[i].kind==1?dataVaddr+globals[i].offset:(globals[i].kind==3?rodataVaddr+globals[i].offset:bssVaddr+globals[i].offset);
        put64(got,8*gotSlot,v);
        Rela r{};r.offset=gotVaddr+8*gotSlot;r.info=1027;r.addend=(int64_t)v;relas.push_back(r);
        gatAddr[gatSymbol(globals[i].name)]=gotVaddr+8*gotSlot;
        ++gotSlot;
    }
    if(hasInit){Rela r{};r.offset=initArrVaddr;r.info=1027;r.addend=(int64_t)(textVaddr+uint64_t(spec.initOffset));relas.push_back(r);}
    // Functions referenced by address (e.g. NativeActivity callback tables) each get a GOT slot
    // holding the run-time function address via an R_AARCH64_RELATIVE relocation (load-bearing:
    // a loader that skipped it would hand the code a null callback and crash on invocation).
    if(nFunc>0){
        std::map<std::string,uint64_t> exportVaddr;
        for(const auto& e:spec.exports)exportVaddr[e.name]=textVaddr+e.offset;
        for(const auto& e:spec.hiddenFuncs)exportVaddr[e.name]=textVaddr+e.offset;
        for(size_t i=0;i<nFunc;++i){
            if(relaxNames.count(spec.funcAddrRefs[i]))continue;
            const auto it=exportVaddr.find(spec.funcAddrRefs[i]);
            if(it==exportVaddr.end())throw Error("internal error: FuncAddr target is not a defined function: "+spec.funcAddrRefs[i]);
            const uint64_t v=it->second;
            const size_t slot=gotSlot+nIO;
            put64(got,8*slot,v);
            Rela r{};r.offset=gotVaddr+8*slot;r.info=1027;r.addend=(int64_t)v;relas.push_back(r);
            gatAddr[gatSymbol(spec.funcAddrRefs[i])]=gotVaddr+8*slot;
            ++gotSlot;
        }
    }
    std::vector<uint8_t> dataBytes=spec.data;
    {
        std::map<std::string,uint64_t> definedVaddr;
        for(const auto& e:spec.exports)definedVaddr[e.name]=textVaddr+e.offset;
        for(const auto& e:spec.hiddenFuncs)definedVaddr[e.name]=textVaddr+e.offset;
        for(const auto& g:globals)
            definedVaddr[g.name]=(g.kind==1?dataVaddr:(g.kind==3?rodataVaddr:bssVaddr))+g.offset;
        std::vector<Rela> importRelas;
        for(const auto& r:spec.dataRelocs){
            if(r.offset>dataBytes.size()||dataBytes.size()-r.offset<8)
                throw Error("internal error: data relocation out of bounds for '"+r.symbol+"'");
            auto it=definedVaddr.find(r.symbol);
            if(it!=definedVaddr.end()){
                const uint64_t v=it->second+(uint64_t)r.addend;
                put64(dataBytes,(size_t)r.offset,v);
                Rela rel{};rel.offset=dataVaddr+r.offset;rel.info=1027;rel.addend=(int64_t)v;
                relas.push_back(rel);
            }else{
                auto di=dynIndex.find(r.symbol);
                if(di==dynIndex.end())
                    throw Error("data relocation references unknown symbol '"+r.symbol+"'");
                Rela rel{};rel.offset=dataVaddr+r.offset;
                rel.info=((uint64_t)di->second<<32)|kRelAbs64;rel.addend=r.addend;
                importRelas.push_back(rel);
            }
        }
        // ABS64 imports ride after the RELATIVE run; they are appended
        // to `relas` once the GLOB_DAT/TLSDESC entries are in (below,
        // via this stash in gatAddr-independent form).
        for(const auto& rel:importRelas)relas.push_back(rel);
        // NOTE: import ABS64 entries now sit between the RELATIVE run
        // and the GLOB_DATs. DT_RELACOUNT counts only the leading
        // RELATIVE run, which stays unbroken; entries after it may be
        // in any order.
    }
    for(size_t i=0;i<nIO;++i){
        const uint64_t slot=gotVaddr+8*(nGotGlobals+i);
        Rela r{};r.offset=slot;r.info=((uint64_t)dynIndex.at(spec.importObjects[i])<<32)|1025;r.addend=0;relas.push_back(r); // R_AARCH64_GLOB_DAT
        gatAddr[gatSymbol(spec.importObjects[i])]=slot;
    }
    // P5 device rounds 1-3: the thread-local TLSDESC descriptor pairs,
    // appended past every GLOB_DAT so the RELATIVE run the loader
    // fast-paths stays unbroken. One R_AARCH64_TLSDESC relocation each:
    // an exported variable references its defined STT_TLS dynsym
    // entry with addend 0 (st_value is the block offset); a hidden
    // one (export restriction) carries symbol index 0 and addend =
    // block offset, the reference-linker hidden-TLS form. The pair
    // is left zeroed in the file, as ld leaves it. This replaced
    // first the initial-exec TPREL64 slot bionic dlopen refuses
    // ("TLS symbol \"(null)\" ... using IE access model", SDK 36),
    // then the trad global-dynamic descriptor pair whose
    // __tls_get_addr returned a small integer on device
    // (td_jni_env / td_set_last_jni_error).
    for(size_t i=0;i<nTls;++i){
        const uint64_t slot=gotVaddr+8*(nGotGlobals+nIO+nGotFunc+2*i);
        Rela rm{};rm.offset=slot;
        rm.info=(uint64_t(tlsExported[i]?tlsDynIndex[i]:0)<<32)|kRelTlsDesc;
        rm.addend=tlsExported[i]?0:(int64_t)tlsGlobals[i].offset;
        relas.push_back(rm);
        gatAddr[gatTlsSymbol(tlsGlobals[i].name)]=slot;
    }
    // Imported thread-locals (@外部变量 线程局部=真): descriptor
    // pairs appended after our own, one R_AARCH64_TLSDESC each
    // naming the undefined STT_TLS entry. The loader's resolver
    // answers the defining module's per-thread offset.
    for(size_t i=0;i<nIT;++i){
        const uint64_t slot=gotVaddr+8*(nGotGlobals+nIO+nGotFunc+2*nTls+2*i);
        Rela rm{};rm.offset=slot;
        rm.info=(uint64_t(dynIndex.at(spec.importTlsObjects[i]))<<32)|kRelTlsDesc;
        rm.addend=0;
        relas.push_back(rm);
        gatAddr[gatTlsSymbol(spec.importTlsObjects[i])]=slot;
    }
    std::vector<uint8_t> plt((size_t)pltSize,0);
    for(size_t i=0;i<nIF;++i){
        const uint64_t slot=gotPltVaddr+8*(3+i);
        Rela r{};r.offset=slot;r.info=((uint64_t)dynIndex.at(spec.importFuncs[i])<<32)|1026;r.addend=0;relasPlt.push_back(r);   // R_AARCH64_JUMP_SLOT
        const uint64_t ins=pltOff+16*i;
        const int64_t page=(int64_t)((slot&~uint64_t(0xfff))-(ins&~uint64_t(0xfff)))>>12;
        // v0.23.66-dev: ADRP's immediate is 21 signed bits, so the page delta
        // has to fit ±2^20 pages (±4 GiB) — the same bound resolveRelocations
        // applies to an ADRP relocation. It was written unchecked here, so an
        // out-of-range delta would have been truncated into a branch to
        // somewhere else entirely. Unreachable today (.plt and .got.plt are
        // tens of bytes apart), but the two paths should not disagree.
        if(page<-(int64_t(1)<<20)||page>=(int64_t(1)<<20))
            throw Error("PLT stub for '"+spec.importFuncs[i]+"': ADRP page delta "+
                        std::to_string(page)+" is out of range (limit ±1048576 pages)");
        const uint32_t imm=uint32_t(page);
        const uint32_t ws[4]={0x90000000u|((imm&3u)<<29)|(((imm>>2)&0x7ffffu)<<5)|16u,   // ADRP x16, page(slot)
                              0xF9400000u|(uint32_t((slot&0xfff)>>3)<<10)|(16u<<5)|17u, // LDR  x17, [x16, #lo12(slot)] (imm12 scaled by 8)
                              0xD61F0000u|(17u<<5),                                      // BR   x17
                              0xD503201Fu};                                              // NOP
        for(int k=0;k<4;++k)for(int b=0;b<4;++b)plt[16*i+(size_t)(4*k+b)]=uint8_t(ws[k]>>(b*8));
    }

    // ---- APS2 packed relocations (compact only) ---------------------------------------------
    // Format (bionic packed relocations; cross-checked against
    // ld.lld --pack-dyn-relocs=android and llvm-readelf decoding
    // of its output): "APS2", SLEB128 count, SLEB128 initial
    // r_offset, then groups of same-r_info relocations sorted by
    // (r_info, r_offset): SLEB128 group size, SLEB128 flags
    // (1 = grouped by info, 8 = has addend), SLEB128 r_info,
    // then per relocation SLEB128 r_offset delta and, when the
    // group has addends, SLEB128 r_addend delta. Offsets and
    // addends are running values; r_info is absolute. A group
    // whose addends all equal the running addend omits them.
    std::vector<uint8_t> packedRelas;
    if(compact){
        std::vector<Rela> all=relas;
        all.insert(all.end(),relasPlt.begin(),relasPlt.end());
        std::stable_sort(all.begin(),all.end(),
            [](const Rela& a,const Rela& b){
                if(a.info!=b.info)return a.info<b.info;
                return a.offset<b.offset;
            });
        auto sleb=[&](int64_t v){
            uint64_t u=uint64_t(v);
            for(;;){
                uint8_t byte=uint8_t(u&0x7fu);
                u>>=7;
                const bool sign=byte&0x40u;
                if((u==0&&!sign)||(u==~uint64_t(0)&&sign)){
                    packedRelas.push_back(byte);
                    break;
                }
                packedRelas.push_back(uint8_t(byte|0x80u));
            }
        };
        packedRelas.insert(packedRelas.end(),{'A','P','S','2'});
        sleb(int64_t(all.size()));
        sleb(0); // initial r_offset
        uint64_t curOff=0;
        int64_t curAdd=0;
        for(size_t i=0;i<all.size();){
            size_t j=i;
            while(j<all.size()&&all[j].info==all[i].info)++j;
            bool hasAdd=false;
            for(size_t k=i;k<j;++k)
                if(all[k].addend!=curAdd)hasAdd=true;
            sleb(int64_t(j-i));
            sleb(hasAdd?9:1);
            sleb(int64_t(all[i].info));
            for(size_t k=i;k<j;++k){
                sleb(int64_t(all[k].offset-curOff));
                curOff=all[k].offset;
                if(hasAdd){
                    sleb(int64_t(uint64_t(all[k].addend)-
                                 uint64_t(curAdd)));
                    curAdd=all[k].addend;
                }
            }
            i=j;
        }
        const uint64_t reservation=
            (relaPltOff+relaPltSize)-relaDynOff;
        if(packedRelas.size()>reservation)
            throw Error("packed relocations ("+
                std::to_string(packedRelas.size())+
                " B) exceed the plain relocation reservation ("+
                std::to_string(reservation)+
                " B); refusing to link");
        for(auto& d:dyn)
            if(d.tag==0x60000012)d.val=packedRelas.size();
    }

    // ---- .dynsym (null, bucket-sorted definitions, then undefined imports) --------------------
    std::vector<Sym> dynsym((size_t)nsym);
    for(size_t j=0;j<gnuDefs.size();++j){const auto& d=gnuDefs[j];Sym& sym=dynsym[gnuSymOffset+j];
        if(d.kind==0){const auto& e=spec.exports[d.sourceIndex];sym.name=expName[d.sourceIndex];sym.info=0x12;sym.shndx=S_TEXT;sym.value=textVaddr+e.offset;sym.size=e.size;}
        else if(d.kind==1){const auto& g=globals[d.sourceIndex];sym.name=glName[d.sourceIndex];sym.info=0x11;sym.shndx=(g.kind==1?S_DATA:(g.kind==3?S_RODATA:S_BSS));
            sym.value=g.kind==1?dataVaddr+g.offset:(g.kind==3?rodataVaddr+g.offset:bssVaddr+g.offset);sym.size=g.size;}
        else {const auto& g=tlsGlobals[d.sourceIndex];sym.name=tlsName[d.sourceIndex];sym.info=0x16;
            sym.shndx=(g.kind==4?(S_TDATA?S_TDATA:S_TBSS):(S_TBSS?S_TBSS:S_TDATA));
            sym.value=g.offset;sym.size=g.size;}}
    for(size_t i=0;i<nIF;++i){Sym& sym=dynsym[dynIndex.at(spec.importFuncs[i])];sym.name=ifName[i];sym.info=0x12;sym.shndx=0;sym.value=0;sym.size=0;}
    // v0.23.81-dev (ELF-P2-2): a name imported both ways keeps the single
    // FUNC entry above: it is the address the GLOB_DAT relocation must bind
    // (a function's address), and re-typing the shared slot OBJECT here
    // would undo the de-duplication.
    for(size_t i=0;i<nIO;++i){if(importFuncSet.count(spec.importObjects[i]))continue;Sym& sym=dynsym[dynIndex.at(spec.importObjects[i])];sym.name=ioName[i];sym.info=0x11;sym.shndx=0;sym.value=0;sym.size=0;}
    for(size_t i=0;i<nIT;++i){Sym& sym=dynsym[dynIndex.at(spec.importTlsObjects[i])];sym.name=itName[i];sym.info=0x16;sym.shndx=0;sym.value=0;sym.size=0;}

    // v0.23.51-dev: .gnu.version — one 16-bit version index per .dynsym entry. The null
    // symbol is VER_NDX_LOCAL (0); every defined symbol (export or global) belongs to the
    // default "aster" version (index 2). Index 1 is the BASE verdef: glibc's
    // _dl_check_map_versions (elf/dl-version.c) skips VER_FLG_BASE entries, so
    // l_versions[1] stays zeroed and _dl_fixup (elf/dl-runtime.c) reads versym 1 as
    // "no version" — so an undefined import left at index 1 binds the defining object's
    // default version: libc's default for a C-library symbol, this project's "aster"
    // for a symbol another Aster .so exports. That is exactly why imports carry 1 and
    // not 2: the writer cannot tell a libc import from a cross-.so one (`extern let
    // counter` is satisfied by libdyn.so, not by libc), and pinning imports to the
    // libc VERNEED (index 3) is fatal at load when the symbol is not libc's
    // ("undefined symbol: counter, version GLIBC_2.17"). The libc.so.6 VERNEED below is
    // the declared build baseline (the round's triad); no symbol references it, so it
    // cannot mis-bind anything.
    std::vector<uint8_t> gnuVersion(gnuVersionSize,0);
    if(!compact){
    for(size_t j=0;j<gnuDefs.size();++j)gnuVersion[(gnuSymOffset+(uint32_t)j)*2]=2;
    for(size_t i=0;i<nIF;++i)gnuVersion[dynIndex.at(spec.importFuncs[i])*2]=1;
    for(size_t i=0;i<nIO;++i)gnuVersion[dynIndex.at(spec.importObjects[i])*2]=1;
    for(size_t i=0;i<nIT;++i)gnuVersion[dynIndex.at(spec.importTlsObjects[i])*2]=1;
    }
    // v0.23.51-dev: the two version tables, laid out little-endian as in writeSharedObject:
    // BASE (VER_FLG_BASE, hash 0) at index 1, "aster" at index 2, verneed aux at 3 —
    // the shape ld itself emits (checked against gcc).
    std::vector<uint8_t> verDef(verDefSize,0),verNeed(verNeedSize,0);
    auto pv32=[&](std::vector<uint8_t>& v,size_t o,uint32_t x){for(int k=0;k<4;++k)v[o+(size_t)k]=uint8_t(x>>(8*k));};
    auto pv16=[&](std::vector<uint8_t>& v,size_t o,uint32_t x){v[o]=uint8_t(x);v[o+1]=uint8_t(x>>8);};
    if(!compact){
    pv16(verDef,0,1);                 // vd_version = 1
    pv16(verDef,2,1);                 // vd_flags = VER_FLG_BASE
    pv16(verDef,4,1);                 // vd_ndx = 1
    pv16(verDef,6,1);                 // vd_cnt = 1
    pv32(verDef,8,0);                 // vd_hash = 0 (BASE versions hash to nothing)
    pv32(verDef,12,20);               // vd_aux
    pv32(verDef,16,28);               // vd_next = 28 (the "aster" Verdef follows)
    pv32(verDef,20,verBaseStr);       // vda_name -> the library's BASE name
    pv32(verDef,24,0);                // vda_next
    pv16(verDef,28,1);                // vd_version = 1
    pv16(verDef,30,0);                // vd_flags = 0
    pv16(verDef,32,2);                // vd_ndx = 2
    pv16(verDef,34,1);                // vd_cnt = 1
    pv32(verDef,36,elfHash("aster")); // vd_hash
    pv32(verDef,40,20);               // vd_aux
    pv32(verDef,44,0);                // vd_next
    pv32(verDef,48,verAsterStr);      // vda_name -> "aster"
    pv32(verDef,52,0);                // vda_next
    pv16(verNeed,0,1);                // vn_version = 1
    pv16(verNeed,2,1);                // vn_cnt = 1
    pv32(verNeed,4,verLibcStr);       // vn_file -> "libc.so.6"
    pv32(verNeed,8,16);               // vn_aux
    pv32(verNeed,12,0);               // vn_next
    pv32(verNeed,16,elfHash("GLIBC_2.17"));  // vna_hash
    pv16(verNeed,20,0);               // vna_flags
    pv16(verNeed,22,3);               // vna_other = 3
    pv32(verNeed,24,verGlibcStr);     // vna_name -> "GLIBC_2.17"
    pv16(verNeed,28,0);               // vna_next
    }

    // ---- DT_HASH over every dynamic symbol ---------------------------------------------------
    std::vector<uint32_t> hash(compact?0:(size_t)(2+uint64_t(nbucket)+uint64_t(nchain)),0u);
    if(!compact){
    hash[0]=nbucket;hash[1]=nchain;
    uint32_t* buckets=hash.data()+2;uint32_t* chains=buckets+nbucket;
    for(uint32_t i=1;i<nchain;++i){const char* q=dynstr.c_str()+dynsym[i].name;uint32_t h=0;
        for(;*q;++q){h=(h<<4)+uint32_t((unsigned char)*q);const uint32_t g=h&0xf0000000u;if(g)h^=g>>24;h&=~g;}
        const uint32_t b=(uint32_t)(h%nbucket);chains[i]=buckets[b];buckets[b]=i;}
    }

    // ---- .gnu.hash (bucket-sorted definitions; undefined imports are not hashed) ----------
    std::vector<uint8_t> gnuHash((size_t)gnuHashSize,0);
    auto put32v=[&](size_t off,uint32_t x){for(int k=0;k<4;++k)gnuHash[off+(size_t)k]=uint8_t(x>>(k*8));};
    auto put64v=[&](size_t off,uint64_t x){for(int k=0;k<8;++k)gnuHash[off+(size_t)k]=uint8_t(x>>(k*8));};
    put32v(0,gnuBucketCount);put32v(4,gnuSymOffset);put32v(8,gnuBloomCount);put32v(12,gnuBloomShift);
    std::vector<uint64_t> bloom(gnuBloomCount,0);
    std::vector<uint32_t> gnuBuckets(gnuBucketCount,0),gnuChains(gnuDefs.size(),0);
    for(size_t j=0;j<gnuDefs.size();++j){
        const auto& def=gnuDefs[j];const uint32_t symIndex=gnuSymOffset+(uint32_t)j;const uint32_t h=def.hash;
        const uint32_t word=(h/64)%gnuBloomCount;
        bloom[word]|=uint64_t(1)<<(h%64);bloom[word]|=uint64_t(1)<<((h>>gnuBloomShift)%64);
        if(gnuBuckets[def.bucket]==0)gnuBuckets[def.bucket]=symIndex;
        gnuChains[j]=h&~1u;
        if(j+1==gnuDefs.size()||gnuDefs[j+1].bucket!=def.bucket)gnuChains[j]|=1u;
    }
    size_t go=16;for(uint32_t i=0;i<gnuBloomCount;++i,go+=8)put64v(go,bloom[i]);
    for(uint32_t i=0;i<gnuBucketCount;++i,go+=4)put32v(go,gnuBuckets[i]);
    for(size_t i=0;i<gnuChains.size();++i,go+=4)put32v(go,gnuChains[i]);

    // ---- relocation resolution ---------------------------------------------------------------
    std::map<std::string,uint64_t> symbolVaddr;std::map<std::string,int> symbolKind;
    for(const auto& e:spec.exports){symbolVaddr[e.name]=textVaddr+e.offset;symbolKind[e.name]=0;}
    for(const auto& e:spec.hiddenFuncs){symbolVaddr[e.name]=textVaddr+e.offset;symbolKind[e.name]=0;}
    for(const auto& kv:gatAddr){symbolVaddr[kv.first]=kv.second;symbolKind[kv.first]=3;}
    for(size_t i=0;i<nIF;++i){symbolVaddr[pltSymbol(spec.importFuncs[i])]=pltOff+16*i;symbolKind[pltSymbol(spec.importFuncs[i])]=0;}
    if(!relaxNames.empty()){
        // Retarget every GAT reference to a relaxed definition at
        // the definition itself. Codegen emits exactly
        // ADRP Rd / ADD Rd,Rd,:lo12: / LDR Rd,[Rd] for a
        // global address (emitGlobalAddress); the pair resolves
        // PC-relative against the symbol and the LDR becomes a
        // NOP. Any other shape around a relaxed reference fails
        // closed naming the symbol, never a silent mis-address.
        for(size_t i=0;i<nDef;++i)if(relaxNames.count(globals[i].name)){
            symbolVaddr[globals[i].name]=(globals[i].kind==1?dataVaddr:(globals[i].kind==3?rodataVaddr:bssVaddr))+globals[i].offset;
            symbolKind[globals[i].name]=3;
        }
        for(const auto& e:spec.hiddenFuncs)if(relaxNames.count(e.name)){
            // Kind stays 0: the same name may also be a CALL26
            // target. directAddrOk below is what licenses the
            // ADRP/ADD pair against it.
            symbolVaddr[e.name]=textVaddr+e.offset;
            symbolKind[e.name]=0;
        }
        std::map<uint64_t,size_t> byPatch;
        for(size_t i=0;i<pending.size();++i)
            if(!byPatch.emplace(pending[i].patch,i).second)
                throw Error("internal error: duplicate relocation patch offset "+std::to_string(pending[i].patch));
        auto wordAt=[&](uint64_t off)->uint32_t{
            if(off+4>text.size())throw Error("internal error: GOT relaxation site out of .text");
            uint32_t w=0;for(int k=0;k<4;++k)w|=uint32_t(text[(size_t)off+k])<<(k*8);return w;
        };
        for(auto& r:pending){
            if(r.symbol.compare(0,12,"__aster_gat_")!=0)continue;
            const std::string base=r.symbol.substr(12);
            if(!relaxNames.count(base))continue;
            if(r.type==275){
                auto it=byPatch.find(r.patch+4);
                if(it==byPatch.end()||pending[it->second].type!=277||(pending[it->second].symbol!=r.symbol&&pending[it->second].symbol!=base))
                    throw Error("GOT relaxation: ADRP for '"+base+"' is not followed by its ADD lo12; refusing to relax");
                if(compactedRelaxPatches.count(r.patch)){
                    // NOP compaction already removed the LDR.
                }else if(wordAt(r.patch+8)!=
                        (0xf9400000u|((wordAt(r.patch)&31u)<<5)|
                         (wordAt(r.patch)&31u))){
                    throw Error("GOT relaxation: address sequence for '"+base+"' does not end in LDR Rd,[Rd]; refusing to relax");
                }else{
                    for(int k=0;k<4;++k)text[(size_t)r.patch+8+k]=uint8_t(0xd503201fu>>(k*8)); // NOP
                }
            }else if(r.type==277){
                auto it=byPatch.find(r.patch-4);
                if(r.patch<4||it==byPatch.end()||pending[it->second].type!=275||(pending[it->second].symbol!=r.symbol&&pending[it->second].symbol!=base))
                    throw Error("GOT relaxation: ADD lo12 for '"+base+"' is not preceded by its ADRP; refusing to relax");
            }else{
                throw Error("GOT relaxation: unexpected relocation type "+std::to_string(r.type)+" for '"+base+"'");
            }
            r.symbol=base;
        }
    }
    resolveRelocations(text,pending,symbolVaddr,symbolKind,textVaddr,false,0,&relaxNames);

    // ---- source-level .symtab/.strtab --------------------------------------------------------
    std::vector<OutSym> outSymbols;
    for(size_t i=0;i<nExp;++i)if(spec.exports[i].name.compare(0,8,"__aster_")!=0)outSymbols.push_back({spec.exports[i].name,0,spec.exports[i].offset,spec.exports[i].size});
    for(const auto& e:spec.hiddenFuncs)if(e.name.compare(0,8,"__aster_")!=0)outSymbols.push_back({e.name,0,e.offset,e.size});
    for(size_t i=0;i<nDef;++i)outSymbols.push_back({globals[i].name,globals[i].kind,globals[i].offset,globals[i].size});
    // v0.23.82-dev (--strip): no source-level table at all — the layout
    // below then places .shstrtab where .symtab would have started, and
    // the emit writes zero table bytes before it.
    const SymTable st=spec.stripSymtab?SymTable{}:buildSymbolTable(outSymbols,textVaddr,dataVaddr,bssVaddr,S_TEXT,S_DATA,S_BSS,rodataVaddr,S_RODATA);
    // Compact (no .tdata file bytes to reach): the section
    // string table and headers follow .dynamic directly; the
    // RELRO page tail is memory-only zero fill, not file bytes.
    const uint64_t symOff=alignUp((compact&&!hasTdata)?dynOff+dynSize:(hasTdata?tdataVaddr+tdataSize:relroEnd),8),symSize=uint64_t(st.syms.size())*sizeof(Sym);
    const uint64_t strOff=symOff+symSize,shstrOff=strOff+st.strtab.size();
    // Compact keeps the full section table + .shstrtab: the
    // size-next two-entry table (null + .text, e_shstrndx=0)
    // was device-rejected by bionic on NX789J SDK 36
    // (2026-12-18, dlopen "has invalid e_shstrndx", both
    // carriers) and reverted; APS2 packed relocations stay.
    // See check-gc-sections section 37.
    const uint16_t emitShnum=shnum;
    const uint64_t shoff=alignUp(shstrOff+shstr.size(),8);
    // Past the section-header table, as in writeSharedObject: no earlier offset moves.
    const uint64_t debugLineOff=hasDebugLine?alignUp(shoff+uint64_t(emitShnum)*sizeof(Shdr),8):0;
    const uint64_t afterDebugLine=hasDebugLine?debugLineOff+spec.debugLine.size():shoff+uint64_t(emitShnum)*sizeof(Shdr);
    const uint64_t debugAbbrevOff=hasDebugInfo?alignUp(afterDebugLine,8):0;
    const uint64_t debugInfoOff=hasDebugInfo?alignUp(debugAbbrevOff+spec.debugAbbrev.size(),8):0;
    // v0.23.32-dev: fill in the addresses .debug_info wrote as zero. A unit's
    // low_pc is .text; a subprogram's its own function; a global's the segment
    // it was laid out in — all of which only exist in this function.
    std::vector<uint8_t> debugInfo=spec.debugInfo;
    if(hasDebugInfo){
        std::map<std::string,uint64_t> symVaddr;
        symVaddr[".text"]=textVaddr;
        for(const auto& e:spec.exports)symVaddr[e.name]=textVaddr+e.offset;
        for(const auto& e:spec.hiddenFuncs)symVaddr[e.name]=textVaddr+e.offset;
        for(const auto& g:globals)symVaddr[g.name]=(g.kind==1?dataVaddr:(g.kind==3?rodataVaddr:bssVaddr))+g.offset;
        for(const auto& p:spec.debugInfoPatches){
            auto it=symVaddr.find(p.symbol);
            if(it==symVaddr.end())throw Error("internal error: .debug_info references a symbol the shared object does not define: "+p.symbol);
            dbgPatchAddress(debugInfo,p.offset,it->second+(uint64_t)p.addend);
        }
    }
    // v0.23.33-dev: and the ones .eh_frame wrote as zero, which are the same
    // question in a shorter form — a displacement from the field itself, so the
    // section's own address has to be known first. The header that lets an
    // unwinder find the table is built here too: one sorted row per FDE.
    const uint64_t afterDebugInfo=hasDebugInfo?debugInfoOff+debugInfo.size():afterDebugLine;
    const uint64_t ehFrameOff=hasEhFrame?alignUp(afterDebugInfo,8):0;
    const uint64_t ehFrameHdrOff=hasEhFrame?alignUp(ehFrameOff+spec.ehFrame.size(),8):0;
    std::vector<uint8_t> ehFrameBytes=spec.ehFrame,ehFrameHdr;
    if(hasEhFrame){
        std::map<std::string,uint64_t> symVaddr;
        symVaddr[".text"]=textVaddr;
        for(const auto& e:spec.exports)symVaddr[e.name]=textVaddr+e.offset;
        for(const auto& e:spec.hiddenFuncs)symVaddr[e.name]=textVaddr+e.offset;
        for(const auto& g:globals)symVaddr[g.name]=(g.kind==1?dataVaddr:(g.kind==3?rodataVaddr:bssVaddr))+g.offset;
        for(const auto& p:spec.ehFramePatches){
            auto it=symVaddr.find(p.symbol);
            if(it==symVaddr.end())throw Error("internal error: .eh_frame references a symbol the shared object does not define: "+p.symbol);
            if(p.offset+4>ehFrameBytes.size())throw Error("internal error: .eh_frame address patch is out of bounds");
            const int64_t disp=(int64_t)(it->second+(uint64_t)p.addend)-(int64_t)(ehFrameOff+p.offset);
            if(disp<-2147483648ll||disp>2147483647ll)throw Error("internal error: .eh_frame displacement does not fit in 32 bits");
            for(int i=0;i<4;++i)ehFrameBytes[(size_t)p.offset+(size_t)i]=uint8_t((uint32_t)disp>>(8*i));
        }
        std::vector<std::pair<uint64_t,uint64_t>> table;
        for(const auto& f:spec.ehFrameFdes){auto it=symVaddr.find(f.first);if(it!=symVaddr.end())table.push_back({it->second,f.second});}
        std::sort(table.begin(),table.end());
        ehFrameHdr.push_back(1);                       // version
        ehFrameHdr.push_back(0x1b);                    // eh_frame_ptr: pcrel sdata4
        ehFrameHdr.push_back(0x03);                    // fde_count: udata4
        ehFrameHdr.push_back(0x3b);                    // table: datarel sdata4
        ehPut32(ehFrameHdr,(uint32_t)((int64_t)ehFrameOff-(int64_t)(ehFrameHdrOff+4)));
        ehPut32(ehFrameHdr,(uint32_t)table.size());
        for(const auto& e:table){
            ehPut32(ehFrameHdr,(uint32_t)((int64_t)e.first-(int64_t)ehFrameHdrOff));
            ehPut32(ehFrameHdr,(uint32_t)((int64_t)(ehFrameOff+e.second)-(int64_t)ehFrameHdrOff));
        }
    }

    // ---- program and section headers ---------------------------------------------------------
    Ehdr h{};initIdent(h,3);h.entry=0;h.phoff=sizeof(Ehdr);h.phentsize=sizeof(Phdr);h.phnum=phnum;
    // Section headers stay in every shape, compact included:
    // dropping them (e_shentsize=0) was device-rejected by
    // bionic's loader ("unsupported e_shentsize: 0x0 (expected
    // 0x40)", NX789J SDK 36, 2026-12-14) even though the ELF
    // spec allows e_shoff=0, and the two-entry table with
    // e_shstrndx=0 was device-rejected the same way
    // ("has invalid e_shstrndx", 2026-12-18). verify-t-apk
    // requires e_shentsize=64 and a valid e_shstrndx naming
    // an SHT_STRTAB so neither can regress silently.
    h.shoff=shoff;h.shentsize=sizeof(Shdr);h.shnum=emitShnum;
    h.shstrndx=S_SHSTR;
    Phdr p0{};p0.type=1;p0.flags=5;p0.offset=0;p0.vaddr=0;p0.paddr=0;p0.filesz=seg0FileEnd;p0.memsz=seg0FileEnd;p0.align=pageSize;
    Phdr pr{};pr.type=1;pr.flags=4;pr.offset=rodataVaddr;pr.vaddr=rodataVaddr;pr.paddr=rodataVaddr;pr.filesz=rodataSize;pr.memsz=rodataSize;pr.align=pageSize;
    // v0.23.52-dev: the writable PT_LOAD reaches past .bss to the end of the
    // thread-local block: .tdata extends its filesz, .tbss only its memsz.
    Phdr p1{};p1.type=1;p1.flags=6;p1.offset=dataVaddr;p1.vaddr=dataVaddr;p1.paddr=dataVaddr;
    p1.filesz=((compact&&!hasTdata)?dynOff+dynSize:(hasTdata?tdataVaddr+tdataSize:relroEnd))-dataVaddr;p1.memsz=dataMemEnd-dataVaddr;p1.align=pageSize;
    Phdr p2{};p2.type=2;p2.flags=6;p2.offset=dynOff;p2.vaddr=dynOff;p2.paddr=dynOff;p2.filesz=dynSize;p2.memsz=dynSize;p2.align=8;
    // v0.23.52-dev: PT_TLS, after PT_DYNAMIC and before PT_GNU_RELRO — the region
    // it describes is deliberately outside RELRO, because .tdata is SHF_WRITE.
    Phdr ptls{};if(hasTls){ptls.type=7;ptls.flags=6;ptls.offset=tdataVaddr;ptls.vaddr=tdataVaddr;ptls.paddr=tdataVaddr;ptls.filesz=tdataSize;ptls.memsz=tlsMemEnd-tdataVaddr;ptls.align=spec.tlsAlign;}
    Phdr p3{};p3.type=0x6474e552;p3.flags=4;p3.offset=relroVaddr;p3.vaddr=relroVaddr;p3.paddr=relroVaddr;p3.filesz=(compact&&!hasTdata)?dynOff+dynSize-relroVaddr:relroEnd-relroVaddr;p3.memsz=relroEnd-relroVaddr;p3.align=1;
    // v0.23.33-dev: the unwind table is read out of the running image, so it
    // rides in a PT_LOAD of its own past every other segment.
    Phdr p4{};if(hasEhFrame){p4.type=1;p4.flags=4;p4.offset=ehFrameOff;p4.vaddr=ehFrameOff;p4.paddr=ehFrameOff;p4.filesz=ehFrameHdrOff+ehFrameHdr.size()-ehFrameOff;p4.memsz=ehFrameHdrOff+ehFrameHdr.size()-ehFrameOff;p4.align=pageSize;}
    Phdr p5{};if(hasEhFrame){p5.type=0x6474e550u;p5.flags=4;p5.offset=ehFrameHdrOff;p5.vaddr=ehFrameHdrOff;p5.paddr=ehFrameHdrOff;p5.filesz=ehFrameHdr.size();p5.memsz=ehFrameHdr.size();p5.align=4;}
    std::vector<Shdr> sh(emitShnum);
    auto setSh=[&](uint16_t i,uint32_t type,uint64_t flags,uint64_t addr,uint64_t off,uint64_t size,uint32_t link,uint32_t info,uint64_t al,uint64_t es){
        if(i>=emitShnum)return;
        Shdr& e=sh[i];e.name=shNameOff[i];e.type=type;e.flags=flags;e.addr=addr;e.offset=off;e.size=size;e.link=link;e.info=info;e.addralign=al;e.entsize=es;};
    setSh(S_TEXT,1,0x6,textVaddr,textOff,text.size(),0,0,4,0);
    setSh(S_PLT,1,0x6,pltOff,pltOff,pltSize,0,0,16,16);
    setSh(S_DYNSYM,11,0x2,dynsymOff,dynsymOff,dynsymSize,S_DYNSTR,1,8,sizeof(Sym));
    setSh(S_DYNSTR,3,0x2,dynstrOff,dynstrOff,dynstrSize,0,0,1,0);
    if(S_HASH)setSh(S_HASH,5,0x2,hashOff,hashOff,hashSize,S_DYNSYM,0,4,4);
    setSh(S_GNUHASH,0x6ffffff6,0x2,gnuHashOff,gnuHashOff,gnuHashSize,S_DYNSYM,0,8,0);
    // Compact: the section describes the APS2 stream itself
    // (size == DT_ANDROID_RELASZ, no Rela entry size -- the
    // stream is not an array of Elf64_Rela); the reservation
    // tail past it is layout padding, not section content.
    if(compact)setSh(S_RELADYN,4,0x2,relaDynOff,relaDynOff,packedRelas.size(),S_DYNSYM,0,8,0);
    else setSh(S_RELADYN,4,0x2,relaDynOff,relaDynOff,relaDynSize,S_DYNSYM,0,8,sizeof(Rela));
    // v0.23.66-dev: sh_info names the section the relocations apply to, which
    // is .got.plt — a JUMP_SLOT fills a slot there, not a stub in .plt. GNU ld
    // writes .got.plt's index (readelf shows Inf 20 where .plt is section 8),
    // so this follows ld rather than the audit's guess of .plt; the suite's GNU
    // ld differential is what settles it. Aster used to write 0, i.e. "these
    // relocations apply to nothing".
    if(S_RELAPLT)setSh(S_RELAPLT,4,0x2,relaPltOff,relaPltOff,relaPltSize,S_DYNSYM,S_GOTPLT,8,sizeof(Rela));
    // v0.23.71-dev: declare the alignment the blobs asked for. The address
    // is already page-aligned and every request is <= 4096, so it satisfies
    // it; the check keeps a future layout change from silently breaking that.
    if(S_RODATA){
        if(spec.rodataAlign>1&&rodataVaddr%spec.rodataAlign)
            throw Error("internal error: .rodata address is not aligned to its declared alignment");
        setSh(S_RODATA,1,0x2,rodataVaddr,rodataVaddr,rodataSize,0,0,spec.rodataAlign,0);
    }
    setSh(S_DATA,1,0x3,dataVaddr,dataVaddr,dataSize,0,0,8,0);
    if(S_GOTPLT)setSh(S_GOTPLT,1,0x3,gotPltVaddr,gotPltVaddr,gotPltSize,0,0,8,0);
    // Compact .got spans PLT slots + GOT (contiguous by layout).
    if(compact)setSh(S_GOT,1,0x3,gotPltVaddr,gotPltVaddr,gotPltSize+gotSize,0,0,8,0);
    else setSh(S_GOT,1,0x3,gotVaddr,gotVaddr,gotSize,0,0,8,0);
    setSh(S_DYNAMIC,6,0x3,dynOff,dynOff,dynSize,S_DYNSTR,0,8,sizeof(Elf64Dyn));
    setSh(S_BSS,8,0x3,bssVaddr,bssVaddr,spec.bssSize,0,0,8,0);
    // v0.23.52-dev: the thread-local sections. .tdata carries the initialized
    // bytes; .tbss is SHT_NOBITS, so its sh_offset is where those bytes end and
    // it owns none — the loader zeroes it for every thread instead.
    if(hasTdata)setSh(S_TDATA,1,0x1|0x2|0x400,tdataVaddr,tdataVaddr,tdataSize,0,0,spec.tlsAlign,0);
    if(hasTbss) setSh(S_TBSS,8,0x1|0x2|0x400,tbssVaddr,tbssVaddr,spec.tbssSize,0,0,spec.tlsAlign,0);
    if(hasInit)setSh(S_INITARR,1,0x3,initArrVaddr,initArrVaddr,initArrSize,0,0,8,0);
    if(S_SYMTAB)setSh(S_SYMTAB,2,0,0,symOff,symSize,S_STRTAB,outSymbols.empty()?0u:1u,8,sizeof(Sym));
    if(S_STRTAB)setSh(S_STRTAB,3,0,0,strOff,st.strtab.size(),0,0,1,0);
    setSh(S_SHSTR,3,0,0,shstrOff,shstr.size(),0,0,1,0);
    if(hasDebugLine)setSh(S_DEBUGLINE,1,0,0,debugLineOff,spec.debugLine.size(),0,0,1,0);
    if(hasDebugInfo){setSh(S_DEBUGABBREV,1,0,0,debugAbbrevOff,spec.debugAbbrev.size(),0,0,1,0);
        setSh(S_DEBUGINFO,1,0,0,debugInfoOff,debugInfo.size(),0,0,1,0);}
    // v0.23.33-dev: SHF_ALLOC, because an unwinder reads both out of the loaded
    // image rather than out of the file — .eh_frame_hdr is what a debugger
    // binary-searches, and .eh_frame is what it lands on.
    if(hasEhFrame){setSh(S_EHFRAME,1,0x2,ehFrameOff,ehFrameOff,ehFrameBytes.size(),0,0,4,0);
        setSh(S_EHFRAMEHDR,1,0x2,ehFrameHdrOff,ehFrameHdrOff,ehFrameHdr.size(),0,0,4,0);}
    // v0.23.51-dev: the three GNU version sections (addr == file offset, loaded read-only).
    if(S_GNUVERSION)setSh(S_GNUVERSION,0x6fffffff,0x2,gnuVersionOff,gnuVersionOff,gnuVersionSize,S_DYNSYM,0,2,2);
    if(S_GNUVERSIOND)setSh(S_GNUVERSIOND,0x6ffffffd,0x2,verDefOff,verDefOff,verDefSize,S_DYNSTR,2,8,0);
    if(S_GNUVERSIONR)setSh(S_GNUVERSIONR,0x6ffffffe,0x2,verNeedOff,verNeedOff,verNeedSize,S_DYNSTR,1,8,0);

    // ---- emit --------------------------------------------------------------------------------
    std::ofstream o(path,std::ios::binary);if(!o)throw Error("cannot create output: "+path);
    // v0.23.81-dev: a failed earlier write leaves tellp() at -1, which cast
    // to uint64_t looks like a position past the target; report the write
    // failure instead of a bogus layout error.
    auto pad=[&](uint64_t target){if(!o)throw Error("failed writing output: "+path);auto pos=(uint64_t)o.tellp();if(pos>target)throw Error("internal ELF layout error");std::vector<char> z((size_t)(target-pos),0);if(!z.empty())o.write(z.data(),z.size());};
    o.write((char*)&h,sizeof h);o.write((char*)&p0,sizeof p0);if(!compact&&!spec.rodata.empty())o.write((char*)&pr,sizeof pr);o.write((char*)&p1,sizeof p1);o.write((char*)&p2,sizeof p2);
    if(hasTls)o.write((char*)&ptls,sizeof ptls);
    o.write((char*)&p3,sizeof p3);
    if(hasEhFrame){o.write((char*)&p4,sizeof p4);o.write((char*)&p5,sizeof p5);}
    pad(textOff);o.write((const char*)text.data(),(std::streamsize)text.size());
    pad(pltOff);if(pltSize)o.write((const char*)plt.data(),(std::streamsize)plt.size());
    pad(dynsymOff);o.write((const char*)dynsym.data(),(std::streamsize)dynsymSize);
    o.write(dynstr.data(),(std::streamsize)dynstr.size());
    if(!compact){pad(hashOff);o.write((const char*)hash.data(),(std::streamsize)hashSize);}
    pad(gnuHashOff);o.write((const char*)gnuHash.data(),(std::streamsize)gnuHashSize);
    if(compact){
        pad(relaDynOff);
        if(!packedRelas.empty())
            o.write((const char*)packedRelas.data(),
                    (std::streamsize)packedRelas.size());
        pad(relaPltOff+relaPltSize); // zero fill past the stream
    }else{
        pad(relaDynOff);if(relaDynSize)o.write((const char*)relas.data(),(std::streamsize)relaDynSize);
        pad(relaPltOff);if(relaPltSize)o.write((const char*)relasPlt.data(),(std::streamsize)relaPltSize);
    }
    // v0.23.51-dev: the three GNU version sections, immediately after .rela.plt.
    if(!compact){
    o.write((const char*)gnuVersion.data(),(std::streamsize)gnuVersionSize);
    pad(verDefOff);o.write((const char*)verDef.data(),(std::streamsize)verDefSize);
    pad(verNeedOff);o.write((const char*)verNeed.data(),(std::streamsize)verNeedSize);
    }
    pad(rodataVaddr);if(rodataSize)o.write((const char*)spec.rodata.data(),(std::streamsize)spec.rodata.size());
    pad(dataVaddr);if(dataSize)o.write((const char*)dataBytes.data(),(std::streamsize)dataBytes.size());
    if(hasInit){pad(initArrVaddr);uint64_t v=textVaddr+uint64_t(spec.initOffset);for(int k=0;k<8;++k)o.put((char)uint8_t(v>>(k*8)));}
    pad(gotPltVaddr);o.write((const char*)gotPlt.data(),(std::streamsize)gotPlt.size());
    pad(gotVaddr);if(gotSize)o.write((const char*)got.data(),(std::streamsize)got.size());
    pad(dynOff);o.write((const char*)dyn.data(),(std::streamsize)dynSize);
    // v0.23.52-dev: .tdata, after .dynamic. It sits past .bss and therefore past
    // RELRO in both the address space and the file, so the file offsets keep
    // ascending. .tbss writes nothing — every byte of it is zero by definition.
    if(hasTdata){pad(tdataVaddr);o.write((const char*)spec.tls.data(),(std::streamsize)tdataSize);}
    if(compact){
        // Full section table + .shstrtab (see above); no
        // .symtab/.strtab in the compact shape.
        pad(shstrOff);o.write(shstr.data(),(std::streamsize)shstr.size());
        pad(shoff);
        o.write((const char*)sh.data(),
                (std::streamsize)(emitShnum*sizeof(Shdr)));
    }else{
        pad(symOff);o.write((const char*)st.syms.data(),(std::streamsize)symSize);
        o.write(st.strtab.data(),(std::streamsize)st.strtab.size());o.write(shstr.data(),(std::streamsize)shstr.size());
        pad(shoff);o.write((const char*)sh.data(),(std::streamsize)(emitShnum*sizeof(Shdr)));
    }
    if(hasDebugLine){pad(debugLineOff);o.write((const char*)spec.debugLine.data(),(std::streamsize)spec.debugLine.size());}
    if(hasDebugInfo){pad(debugAbbrevOff);o.write((const char*)spec.debugAbbrev.data(),(std::streamsize)spec.debugAbbrev.size());
        pad(debugInfoOff);o.write((const char*)debugInfo.data(),(std::streamsize)debugInfo.size());}
    if(hasEhFrame){pad(ehFrameOff);o.write((const char*)ehFrameBytes.data(),(std::streamsize)ehFrameBytes.size());
        pad(ehFrameHdrOff);o.write((const char*)ehFrameHdr.data(),(std::streamsize)ehFrameHdr.size());}
    if(!o)throw Error("failed writing shared object");
    // v0.23.81-dev (CLI-P2-2): close() flushes the stream buffer, so a full
    // disk only surfaces here for outputs smaller than the buffer. Without
    // this the destructor swallowed the ENOSPC and the command exited 0.
    // Same pattern as writeElfBytes.
    o.close();
    if(!o)throw Error("failed closing shared object: "+path);
    return compactedCount;
}

// Link one or more ET_REL *PIC* objects (produced by `build-obj --pic`) into one shared object.
// Symbols still undefined after the merge become cross-.so imports: functions through a PLT stub
// and JUMP_SLOT relocation, objects through a GOT slot and GLOB_DAT relocation.
// v0.23.77-dev (audit A-21): run-time global initializers run in *link order*,
// and every object chains its own initializer into one list, so an initializer
// that reads a global another object initializes is a trap when that object
// comes later: the read sees the zero the linker placed and the program carries
// a null (or a zero) to the end. Refuse the inverted dependency instead —
// "initializers run in link order" stays the rule, but breaking it is loud.
static void checkInitOrder(const std::vector<std::string>& inputs,
                           const std::map<std::string,size_t>& ownerOf,
                           const std::map<size_t,std::set<std::string>>& initRefs,
                           const std::map<size_t,std::string>& initNameByInput){
    for(const auto& kv:initNameByInput){
        const size_t i=kv.first;
        auto refs=initRefs.find(i);
        if(refs==initRefs.end())continue;
        for(const auto& sym:refs->second){
            auto owner=ownerOf.find(sym);
            if(owner==ownerOf.end()||owner->second==i)continue;
            const size_t j=owner->second;
            if(!initNameByInput.count(j))continue;
            if(j>i)
                throw Error(inputs[i]+": its run-time global initializer reads '"+sym+
                            "', which "+inputs[j]+" sets in its own initializer; initializers run in "
                            "link order, so "+inputs[j]+" must be listed before "+inputs[i]);
        }
    }
}
void linkSharedObjects(const std::vector<std::string>& inputs,const std::string& output,
                       const std::string& sonameIn,const std::vector<std::string>& needed,
                       // v0.23.54-dev: page size for the loadable segments (see writeElfBytes
                       // for the Android 16 KB reasoning). Default 4096 keeps bytes identical.
                       // v0.23.82-dev: --gc-sections prunes functions and data
                       // unreachable from ANativeActivity_onCreate/main/
                       // JNI_OnLoad (plus every __aster_init); --strip drops
                       // the source-level .symtab/.strtab from the output.
                       uint64_t pageSize,bool gcSections,bool stripSymtab,bool verbose,
                       const std::vector<std::string>& gcKeep,GcReport* gcReport,
                       const std::vector<std::string>* exportOnly,
                       const std::vector<std::string>& gcWeak,
                       const std::vector<std::string>* objectKeys,
                       const AntiTamperOptions* antiTamper,
                       const std::map<std::string,std::string>& importLibraries,
                       bool compactLayoutAllowed){
    if(inputs.empty())throw Error("link-so requires at least one input object");
    LinkTimer linkTimer;
    // Incremental link units: resolve each input to its parsed
    // object + gc graph, reusing the resident cache by content
    // key when the caller supplied one. Only changed objects
    // are re-parsed/re-graphed; prune compacts from the
    // pristine units, so reuse cannot change output bytes.
    std::vector<std::shared_ptr<LinkUnit>> units;
    units.reserve(inputs.size());
    int unitHits=0,unitMisses=0;
    for(size_t i=0;i<inputs.size();++i){
        std::string key;
        if(objectKeys&&i<objectKeys->size())key=(*objectKeys)[i];
        units.push_back(linkUnitFor(inputs[i],key,unitHits,unitMisses));
    }
    linkTimer.mark("parse-objects");
    std::vector<ParsedObject> parsedObjects;
    GcStats gcStats;
    gcStats.linkUnitHits=unitHits;
    gcStats.linkUnitMisses=unitMisses;
    if(gcSections){
        // Volume3: with an exportOnly set the caller has named
        // every platform-lookup entry, so those are the roots;
        // rooting ANativeActivity_onCreate unconditionally kept
        // a dead stub in activity-carrier packages. Without
        // exportOnly (plain link-so) keep the historical trio.
        std::vector<std::string> roots;
        if(exportOnly)roots=*exportOnly;
        else roots={"ANativeActivity_onCreate","main","JNI_OnLoad"};
        roots.insert(roots.end(),gcKeep.begin(),gcKeep.end());
        const std::set<std::string> weakSet(gcWeak.begin(),gcWeak.end());
        gcStats=pruneLinkUnits(units,roots,weakSet,parsedObjects);
        gcStats.linkUnitHits=unitHits;
        gcStats.linkUnitMisses=unitMisses;
        linkTimer.mark("gc-prune");
        if(gcReport){
            gcReport->ran=true;
            gcReport->skipped=gcStats.skipped;
            gcReport->skipReason=gcStats.skipReason;
            gcReport->functionsTotal=gcStats.functionsTotal;
            gcReport->functionsKept=gcStats.functionsKept;
            gcReport->dataTotal=gcStats.dataTotal;
            gcReport->dataKept=gcStats.dataKept;
            gcReport->dataRelocsTotal=gcStats.dataRelocsTotal;
            gcReport->dataRelocsKept=gcStats.dataRelocsKept;
            gcReport->textBytesTotal=gcStats.textBytesTotal;
            gcReport->textBytesKept=gcStats.textBytesKept;
            gcReport->keptNames=gcStats.keptNames;
            gcReport->keepReasons=gcStats.keepReasons;
            gcReport->keepSizes=gcStats.keepSizes;
            gcReport->keepSections=gcStats.keepSections;
            gcReport->weakPrunedNames=gcStats.weakPrunedNames;
            gcReport->linkUnitHits=gcStats.linkUnitHits;
            gcReport->linkUnitMisses=gcStats.linkUnitMisses;
        }
        if(verbose){
            if(gcStats.skipped)
                std::cout<<"aster: verbose: link-so: gc-sections skipped ("<<(gcStats.skipReason.empty()?"nothing pruned":gcStats.skipReason)<<")\n"<<std::flush;
            else
                std::cout<<"aster: verbose: link-so: gc-sections kept "<<gcStats.functionsKept<<"/"<<gcStats.functionsTotal
                         <<" functions ("<<gcStats.textBytesKept<<"/"<<gcStats.textBytesTotal<<" .text bytes) and "
                         <<gcStats.dataKept<<"/"<<gcStats.dataTotal<<" data objects ("
                         <<gcStats.dataBytesKept<<"/"<<gcStats.dataBytesTotal<<" file bytes, "
                         <<gcStats.bssBytesKept<<"/"<<gcStats.bssBytesTotal<<" bss bytes, "
                         <<gcStats.dataRelocsKept<<"/"<<gcStats.dataRelocsTotal<<" data relocations)\n"<<std::flush;
            if(!gcStats.weakPrunedNames.empty()){
                std::cout<<"aster: verbose: link-so: weak-pruned "
                         <<gcStats.weakPrunedNames.size()<<" symbol(s):";
                for(const auto& n:gcStats.weakPrunedNames)std::cout<<" "<<n;
                std::cout<<"\n"<<std::flush;
            }
        }
    }
    if(!gcSections){
        parsedObjects.reserve(units.size());
        for(const auto& unit:units)parsedObjects.push_back(unit->obj);
        if(gcReport){
            gcReport->linkUnitHits=unitHits;
            gcReport->linkUnitMisses=unitMisses;
        }
    }
    std::vector<uint8_t> mergedText,mergedData,mergedRodata,mergedTls;uint64_t mergedBss=0,mergedTbss=0,maxTlsAlign=kTlsBlockAlign,maxRodataAlign=1;
    std::vector<uint64_t> textBases;
    struct Def{uint64_t off;uint32_t kind;uint64_t size;}; // 0 = .text, 1 = .data, 2 = .bss, 3 = .rodata, 4 = .tdata (TLS), 5 = .tbss (TLS)
    std::map<std::string,Def> definitions;
    std::vector<LinkPending> pending;
    std::vector<DataReloc> mergedDataRelocs;
    std::map<size_t,std::string> initNameByInput;
    // v0.23.77-dev (audit A-21): symbol -> input that defines it, and the
    // symbols each input's run-time initializer touches.
    std::map<std::string,size_t> ownerOf;
    std::map<size_t,std::set<std::string>> initRefs;
    // -g: one line program per input object, concatenated and raised to each
    // object's text address exactly as linkObjects does.
    std::vector<uint8_t> mergedDebugLine;
    std::vector<std::pair<uint64_t,uint64_t>> debugLineFixups;
    // v0.23.32-dev: the units themselves, merged the same way — one per object,
    // each address left for writeSharedObjectDyn, which knows the segment
    // addresses. A unit's low_pc addend is its object's offset in the text.
    std::vector<uint8_t> mergedDebugInfo,mergedDebugAbbrev;
    std::vector<DebugInfoBlob::Patch> debugInfoFixups;
    // v0.23.33-dev: the same question for the unwind table. Each input's FDEs
    // are taken apart into (function, range, CFI program) and rebuilt once the
    // shared object exists, because an FDE names its function by displacement
    // from itself and the writer is the first place that knows an address.
    std::vector<uint8_t> ehCie;
    struct EhEntry { std::string symbol; int64_t addend=0; uint64_t range=0; std::vector<uint8_t> cfi; size_t inputIndex=0; };
    std::vector<EhEntry> ehEntries;
    auto remapPrivateStringSymbol=[](const std::string& name,size_t inputIndex){
        const std::string direct="__aster_string_";
        const std::string got="__aster_gat___aster_string_";
        if(name=="__aster_empty_string")return std::string("__aster_empty_string_obj")+std::to_string(inputIndex);
        if(name.compare(0,got.size(),got)==0)return std::string("__aster_gat___aster_string_obj")+std::to_string(inputIndex)+"_"+name.substr(got.size());
        if(name.compare(0,direct.size(),direct)==0)return std::string("__aster_string_obj")+std::to_string(inputIndex)+"_"+name.substr(direct.size());
        return name;
    };
    for(size_t i=0;i<inputs.size();++i){const std::string& input=inputs[i];const ParsedObject& obj=parsedObjects[i];
        // v0.23.79-dev (D-03): only a data symbol can be the subject of the A-21
        // order rule; a function definition is not global state an initializer reads.
        for(const auto& s:obj.symbols)if(s.shndx!=0&&!s.name.empty()&&(s.info&0xfu)!=2)ownerOf.emplace(remapPrivateStringSymbol(s.name,i),i);
        {
            uint64_t initLo=0,initHi=0;bool haveInit=false;
            for(const auto& s:obj.symbols)if(s.name==kInitSymbol&&s.shndx!=0){initLo=s.value;initHi=s.value+s.size;haveInit=true;}
            // v0.23.79-dev (D-03): a direct CALL26 is a call, not a read of another
            // object's global. Keep address/data relocations (275/277/GAT).
            if(haveInit)for(const auto& r:obj.relocs)if(r.offset>=initLo&&r.offset<initHi&&r.type!=283){
                std::string sym=r.symbol;
                if(sym.compare(0,12,"__aster_gat_")==0)sym=sym.substr(12);
                initRefs[i].insert(sym);
            }
        }
        while(obj.dataAlign>1&&mergedData.size()%obj.dataAlign)mergedData.push_back(0);
        while(obj.bssAlign>1&&mergedBss%obj.bssAlign)++mergedBss;
        while(obj.rodataAlign>1&&mergedRodata.size()%obj.rodataAlign)mergedRodata.push_back(0);
        if(obj.rodataAlign>maxRodataAlign)maxRodataAlign=obj.rodataAlign;
        // v0.23.52-dev: the thread-local block, merged exactly as linkObjects
        // does — the alignment padding has to be part of this object's base
        // before any symbol is offset against it.
        while(obj.tdataAlign>1&&mergedTls.size()%obj.tdataAlign)mergedTls.push_back(0);
        // v0.23.77-dev (audit A-17): a thread-local's offset is its place in the
        // merged TLS block, so each input's .tbss has to start on a boundary its
        // own alignment asks for — exactly what .tdata above does. Without this
        // a 4-byte object followed by an 8-byte one put the u64 at offset 4:
        // legal for LDR, a fault for LDAXR/STLXR, and not the alignment the ABI
        // promises a `tls let x: u64`. The section base alone was aligned.
        while(obj.tbssAlign>1&&mergedTbss%obj.tbssAlign)++mergedTbss;
        const uint64_t tlsBase=mergedTls.size();
        const uint64_t textBase=mergedText.size(),dataBase=mergedData.size(),bssBase=mergedBss,rodataBase=mergedRodata.size();
        textBases.push_back(textBase);
        // v0.23.52-dev: `__aster_tls_block` is the marker a static image reads
        // PT_TLS's size from. A shared object's PT_TLS is sized by the writer
        // from the merged block, so the marker is dropped rather than becoming
        // a stray thread-local named "block". parseObject has already checked
        // that it has the shape codegen emits.
        for(const auto& s:obj.symbols){if((s.info>>4)!=1||s.name.empty()||s.shndx==0)continue;Def def{};
            if(s.shndx==(uint16_t)obj.textIndex){def.kind=0;def.off=textBase+s.value;def.size=s.size;}
            else if(obj.dataIndex>=0&&s.shndx==(uint16_t)obj.dataIndex){def.kind=1;def.off=dataBase+s.value;def.size=s.size;}
            else if(obj.bssIndex>=0&&s.shndx==(uint16_t)obj.bssIndex){def.kind=2;def.off=bssBase+s.value;def.size=s.size;}
            else if(obj.rodataIndex>=0&&s.shndx==(uint16_t)obj.rodataIndex){def.kind=3;def.off=rodataBase+s.value;def.size=s.size;}
            // v0.23.52-dev: the zero-initialized half, against the .tbss bytes
            // merged so far; the block-aligned .tbss base is added after the
            // loop, once every object's .tdata has been merged.
            else if(obj.tlsIndex>=0&&s.shndx==(uint16_t)obj.tlsIndex){def.kind=4;def.off=tlsBase+s.value;def.size=s.size;}
            else if(obj.tbssIndex>=0&&s.shndx==(uint16_t)obj.tbssIndex){def.kind=5;def.off=mergedTbss+s.value;def.size=s.size;}
            else throw Error(input+": global symbol in an unsupported section: "+s.name);
            if(s.name=="__aster_tls_block")continue;   // per-object block marker, validated above
            if(s.name=="_start")throw Error(input+": a shared object must not define _start; build the object with --pic");
            std::string defName=remapPrivateStringSymbol(s.name,i);
            // A PIC object carries a thread-local as `__aster_tls_<name>`; the
            // writer wants the source-level name, which is what build-so hands
            // it, so the two paths lay out the same block from the same names.
            if((def.kind==4||def.kind==5)&&s.name.compare(0,12,"__aster_tls_")==0)defName=s.name.substr(12);
            if(defName==kInitSymbol){defName=initNameByInput.empty()?std::string(kInitSymbol):std::string(kInitSymbol)+"$"+std::to_string(initNameByInput.size());initNameByInput[i]=defName;}
            auto inserted=definitions.emplace(defName,def);if(!inserted.second)throw Error("duplicate global symbol '"+defName+"' across input objects");
        }
        for(const auto& r:obj.relocs)pending.push_back({textBase+r.offset,remapPrivateStringSymbol(r.symbol,i),r.addend,r.type,i});
        for(const auto& r:obj.dataRelocs)
            mergedDataRelocs.push_back({dataBase+r.offset,remapPrivateStringSymbol(r.symbol,i),r.addend});
        if(!obj.debugLine.empty()){
            const uint64_t dlBase=mergedDebugLine.size();
            mergedDebugLine.insert(mergedDebugLine.end(),obj.debugLine.begin(),obj.debugLine.end());
            for(uint64_t site:obj.debugLinePatches)debugLineFixups.push_back({dlBase+site,textBase});
        }
        if(!obj.debugInfo.empty()){
            const uint64_t diBase=mergedDebugInfo.size();
            mergedDebugInfo.insert(mergedDebugInfo.end(),obj.debugInfo.begin(),obj.debugInfo.end());
            for(const auto& p:obj.debugInfoPatches)
                debugInfoFixups.push_back({diBase+p.offset,p.symbol,p.symbol==".text"?(int64_t)textBase:p.addend});
            // v0.23.77-dev (audit A-13): every unit is decoded through the one
            // abbreviation table the link keeps, so the tables have to agree. A
            // stale object (built before an abbreviations change) merged into a
            // fresh one used to corrupt every later unit in silence; say so
            // instead, the way a differing .eh_frame CIE already does.
            if(mergedDebugAbbrev.empty())mergedDebugAbbrev=obj.debugAbbrev;
            else if(mergedDebugAbbrev!=obj.debugAbbrev)
                throw Error(input+": .debug_abbrev differs from the first input object's; rebuild every -g input with the same compiler");
            // v0.23.77-dev (audit A-12): the unit's stmt_list becomes the offset
            // of this object's own line program in the merged .debug_line.
            if(obj.hasDebugStmtList){
                const uint64_t lineOff=obj.debugLine.empty()?0:mergedDebugLine.size()-obj.debugLine.size();
                for(int k=0;k<4;++k)mergedDebugInfo[diBase+obj.debugStmtListOff+(size_t)k]=(uint8_t)(lineOff>>(8*k));
            }
        }
        if(!obj.ehFrameFdes.empty()){
            // Every FDE is rebuilt against one CIE at the start of the merged
            // section. That is only correct while the inputs share a CIE: the
            // CIE carries the initial unwind rules and code alignment, so an
            // FDE from a different one cannot be attached to this header.
            if(ehCie.empty())ehCie=obj.ehFrameCie;
            else if(ehCie!=obj.ehFrameCie)throw Error(input+": .eh_frame CIE differs from the first input object; this link supports one CIE");
            for(const auto& f:obj.ehFrameFdes)ehEntries.push_back({remapPrivateStringSymbol(f.symbol,i),f.addend,f.range,f.cfi,i});
        }
        mergedText.insert(mergedText.end(),obj.text.begin(),obj.text.end());
        mergedData.insert(mergedData.end(),obj.data.begin(),obj.data.end());
        mergedRodata.insert(mergedRodata.end(),obj.rodata.begin(),obj.rodata.end());
        mergedBss+=obj.bssSize;
        // v0.23.52-dev: the thread-local bytes and the zeroed tail after them.
        // The tail carries no bytes anywhere; the loader zeroes it per thread.
        mergedTls.insert(mergedTls.end(),obj.tdata.begin(),obj.tdata.end());
        mergedTbss+=obj.tbssSize;
        // v0.23.66-dev: .tbss carries an alignment of its own, and an object
        // with no .tdata at all used to contribute none — its zero-initialized
        // thread-locals asked for an alignment the merged block never saw.
        if(obj.tdataAlign>maxTlsAlign)maxTlsAlign=obj.tdataAlign;
        if(obj.tbssAlign>maxTlsAlign)maxTlsAlign=obj.tbssAlign;
    }
    // v0.23.52-dev: the .tbss base of the merged block, added now that every
    // object's .tdata has been merged and the .tbss part's start is final.
    // v0.23.76-dev: this linker hands kind-5 offsets straight to the writer,
    // which resolves them as tlsVaddr + off, so the .tbss base must be added
    // here. linkObjects instead resolves kind 5 as tbssVaddr + off and must
    // not add it a second time.
    if(!mergedTls.empty()||mergedTbss>0){const uint64_t tb=alignUp(mergedTls.size(),maxTlsAlign);
        for(auto& kv:definitions)if(kv.second.kind==5)kv.second.off+=tb;}
    // Chain per-object run-time global initializers in input order (same rule as link-obj).
    uint64_t initEndOff=0;bool hasInitEnd=false;std::string firstInit;
    checkInitOrder(inputs,ownerOf,initRefs,initNameByInput);   // v0.23.77-dev (audit A-21)
    if(!initNameByInput.empty()){
        std::vector<size_t> initOrder;for(const auto& kv:initNameByInput)initOrder.push_back(kv.first);
        firstInit=initNameByInput[initOrder.front()];
        for(size_t oi=0;oi<initOrder.size();++oi){const std::string next=(oi+1<initOrder.size())?initNameByInput[initOrder[oi+1]]:std::string("__aster_init_end");
            for(auto& pr:pending)if(pr.inputIndex==initOrder[oi]&&pr.symbol==kInitNextSymbol)pr.symbol=next;}
        initEndOff=mergedText.size();for(int k=0;k<4;++k)mergedText.push_back(uint8_t(0xd65f03c0u>>(k*8)));hasInitEnd=true;
    }
    if(exportOnly&&!mergedRodata.empty()){
        // Runtime-gc .rodata string dedup: each TU interns its own
        // string literals, so identical bytes repeat across the
        // app/bootstrap/runtime objects (template: 1,506 rodata
        // symbols, 475 duplicate contents, 6,825 B). Under an
        // export restriction the string globals are hidden, so
        // aliasing identical contents to one copy is unobservable
        // except through pointer equality of distinct literals,
        // which no contract here promises. Only compiler string
        // globals dedup; embed/other rodata keeps its own bytes
        // and an alignment its merged offset already proves.
        // Rebuild .rodata from the defined globals; padding
        // between them is dropped. R5: peer register-table blob
        // strings (__aster_reg_string_*) dedup too, and a string
        // whose bytes are the suffix of an already-packed longer
        // string aliases into it (strings pack longest-first so
        // the longer copy is present; suffix aliasing is the
        // same unobservable-pointer-equality class as exact
        // dedup, and string globals are byte arrays).
        auto isStringName=[](const std::string& name){
            return name.rfind("__aster_string_",0)==0||
                   name.rfind("__aster_p4_string_",0)==0||
                   name.rfind("__aster_reg_string_",0)==0||
                   name.rfind("__aster_empty_string",0)==0;
        };
        std::vector<std::pair<uint64_t,std::string>> roOrder;
        for(const auto& d:definitions)
            if(d.second.kind==3)roOrder.push_back({d.second.off,d.first});
        std::sort(roOrder.begin(),roOrder.end());
        std::stable_partition(roOrder.begin(),roOrder.end(),
            [&](const std::pair<uint64_t,std::string>& e){
                return isStringName(e.second);
            });
        std::stable_sort(roOrder.begin(),
            std::partition_point(roOrder.begin(),roOrder.end(),
                [&](const std::pair<uint64_t,std::string>& e){
                    return isStringName(e.second);
                }),
            [&](const std::pair<uint64_t,std::string>& a,
                const std::pair<uint64_t,std::string>& b){
                return definitions.at(a.second).size>
                       definitions.at(b.second).size;
            });
        std::map<std::string,uint64_t> seen; // content -> new offset
        std::vector<uint8_t> packed;
        for(const auto& entry:roOrder){
            Def& def=definitions.at(entry.second);
            const bool isString=isStringName(entry.second);
            std::string content;
            if(isString&&def.off+def.size<=mergedRodata.size())
                content.assign((const char*)mergedRodata.data()+def.off,
                               (size_t)def.size);
            auto it=isString?seen.find(content):seen.end();
            if(it!=seen.end()){
                def.off=it->second;
                continue;
            }
            if(isString&&!content.empty()){
                bool aliased=false;
                for(const auto& kv:seen){
                    const std::string& longer=kv.first;
                    if(longer.size()>content.size()&&
                       longer.compare(longer.size()-content.size(),
                                      content.size(),content)==0){
                        def.off=kv.second+
                            (longer.size()-content.size());
                        aliased=true;
                        break;
                    }
                }
                if(aliased)continue;
            }
            uint64_t align=maxRodataAlign;
            if(def.off>0){
                const uint64_t low=def.off&(~def.off+1);
                if(low<align)align=low;
            }
            if(align==0)align=1;
            const uint64_t off=alignUp(packed.size(),align);
            if(packed.size()<off)packed.resize((size_t)off,0);
            if(def.off+def.size<=mergedRodata.size())
                packed.insert(packed.end(),
                              mergedRodata.begin()+(size_t)def.off,
                              mergedRodata.begin()+(size_t)(def.off+def.size));
            else
                packed.resize((size_t)(off+def.size),0);
            def.off=off;
            if(isString)seen.emplace(std::move(content),off);
        }
        mergedRodata.swap(packed);
    }
    // ---- Anti-tamper layout + constant encoding (2026-12-19) ----
    // Formal packages only (the caller decides; debug packages
    // pass enabled=false and keep the plain encoding, with the
    // mapping still recorded). Two transforms run here on the
    // merged image, before the writer's compaction/equivalent
    // encoding: XOR-encoded immediates with a run-time restore,
    // and a rotated function/data layout. Both are
    // deterministic in the seed (derived from the package
    // identity by the caller), so identical inputs reproduce
    // identical bytes and the joint-link cache stays sound
    // with the seed in its key.
    AntiTamperReport antiReport;
    std::map<std::string,std::pair<int,uint64_t>> mappingOriginal;
    // Old merged-text word index -> new word index, composed
    // across the XOR insertion and the layout rotation; the
    // weak-NOP sites below are named in old coordinates.
    std::vector<uint64_t> textWordRemap;
    if(antiTamper&&(antiTamper->mapping||antiTamper->enabled)){
        for(const auto& d:definitions)
            mappingOriginal[d.first]={int(d.second.kind),
                                      d.second.off};
    }
    if(antiTamper&&antiTamper->enabled){
        if(!mergedDebugLine.empty()||!mergedDebugInfo.empty()||
           !ehEntries.empty())
            throw Error("anti-tamper encoding does not combine "
                        "with debug/eh_frame address maps; "
                        "refusing to link (use --no-anti-tamper "
                        "for inspection builds)");
        antiReport.enabled=true;
        antiReport.seed=antiTamper->seed;
        auto wordAt=[&](const std::vector<uint8_t>& t,uint64_t off){
            uint32_t w=0;
            for(int k=0;k<4;++k)w|=uint32_t(t[(size_t)off+k])<<(k*8);
            return w;
        };
        // Functions in merged order; the gc-compacted inputs
        // tile the merged text exactly (plus the init-end RET).
        struct FnBlock{std::string name;uint64_t off=0,size=0;};
        std::vector<FnBlock> funcs;
        for(const auto& d:definitions)
            if(d.second.kind==0)
                funcs.push_back({d.first,d.second.off,d.second.size});
        std::sort(funcs.begin(),funcs.end(),
                  [](const FnBlock& a,const FnBlock& b){
                      return a.off<b.off;});
        uint64_t tileEnd=0;
        bool tiles=true;
        for(const auto& f:funcs){
            if(f.off!=tileEnd||f.size%4)tiles=false;
            tileEnd=f.off+f.size;
        }
        if(tileEnd+(hasInitEnd?4:0)!=mergedText.size())tiles=false;
        if(!tiles)
            throw Error("anti-tamper: merged .text is not tiled "
                        "by defined functions; refusing to "
                        "transform a shape the pass does not model");
        std::vector<uint8_t> patchBmp(mergedText.size()/4,0);
        for(const auto& r:pending)
            if(r.patch%4==0&&r.patch/4<patchBmp.size())
                patchBmp[(size_t)(r.patch/4)]=1;
        auto isPatch=[&](uint64_t off)->bool{
            return off%4==0&&off/4<patchBmp.size()&&
                   patchBmp[(size_t)(off/4)];
        };
        // A relocation addend into a function names a byte
        // offset inside it; inserting before that offset would
        // move the target the addend means. Such functions
        // keep their plain immediates.
        std::unordered_set<std::string_view> addendFuncs;
        for(const auto& r:pending)
            if(r.addend!=0)addendFuncs.insert(r.symbol);
        for(const auto& r:mergedDataRelocs)
            if(r.addend!=0)addendFuncs.insert(r.symbol);
        auto signExt=[&](uint32_t v,int bits)->int64_t{
            const uint32_t sign=1u<<(bits-1);
            return int64_t(int32_t((v^sign)-sign));
        };
        // ---- XOR-encoded immediates ----
        // MOVZ (W|X)d,#imm with imm>=512 becomes
        // MOVZ (W|X)d,#(imm^0xffff) ; EOR (W|X)d,(W|X)d,#0xffff
        // so the shipped immediate is the complement and the
        // register value after the pair is bit-identical
        // (EOR immediate is flag-preserving). The threshold
        // keeps the inserted restores to the constants that
        // carry fingerprint weight (JNI vtable offsets, sizes,
        // masks) instead of every small literal: measured on
        // the template, encoding every nonzero MOVZ costs
        // ~+350 B deflated, imm>=512 costs ~+30 B.
        {
            std::vector<uint8_t> newText;
            newText.reserve(mergedText.size()+4096);
            textWordRemap.assign(mergedText.size()/4,0);
            size_t xorSites=0;
            for(const auto& f:funcs){
                const uint64_t words=f.size/4;
                std::vector<uint64_t> inserts; // word idx in fn
                bool shapeOk=!addendFuncs.count(f.name);
                for(uint64_t i=0;i<words&&shapeOk;++i){
                    const uint64_t off=f.off+i*4;
                    const uint32_t w=wordAt(mergedText,off);
                    if(isPatch(off))continue;
                    // Internal PC-relative branches must land
                    // inside this function (or on its end):
                    // their immediate is recomputed below for
                    // the insertions it crosses. A branch out
                    // of the function without a relocation is a
                    // shape this pass does not model.
                    int64_t target=-1;
                    if((w>>26)==0x05||(w>>26)==0x25)
                        target=(int64_t)off+
                            signExt(w&0x3ffffffu,26)*4;
                    else if(((w>>24)==0x54&&!(w&0x10u))||
                            ((w>>24)&0x7eu)==0x34)
                        target=(int64_t)off+
                            signExt((w>>5)&0x7ffffu,19)*4;
                    else if(((w>>24)&0x7eu)==0x36)
                        target=(int64_t)off+
                            signExt((w>>5)&0x3fffu,14)*4;
                    else if((w&0x1f000000u)==0x10000000u){
                        if(w&0x80000000u)shapeOk=false; // bare ADRP
                        else{
                            const uint32_t imm21=
                                ((w>>5)&0x7ffffu)<<2|((w>>29)&0x3u);
                            target=(int64_t)off+signExt(imm21,21);
                            if(target%4)shapeOk=false;
                        }
                    }else if(((w>>24)&0x3fu)==0x18||
                             ((w>>24)&0x3fu)==0x1c)
                        target=(int64_t)off+
                            signExt((w>>5)&0x7ffffu,19)*4;
                    if(target>=0&&
                       (target<(int64_t)f.off||
                        target>(int64_t)(f.off+f.size)))
                        shapeOk=false;
                }
                if(shapeOk){
                    for(uint64_t i=0;i<words;++i){
                        const uint64_t off=f.off+i*4;
                        if(isPatch(off))continue;
                        const uint32_t w=wordAt(mergedText,off);
                        if((w&0xffe00000u)==0x52800000u||
                           (w&0xffe00000u)==0xd2800000u){
                            const uint32_t imm=(w>>5)&0xffffu;
                            if(imm>=512)inserts.push_back(i);
                        }
                    }
                }
                auto insBefore=[&](uint64_t wordIdx)->uint64_t{
                    return (uint64_t)(std::lower_bound(
                        inserts.begin(),inserts.end(),wordIdx)-
                        inserts.begin());
                };
                const uint64_t newOff=newText.size();
                for(uint64_t i=0;i<words;++i){
                    const uint64_t off=f.off+i*4;
                    uint32_t w=wordAt(mergedText,off);
                    textWordRemap[(size_t)(off/4)]=
                        newText.size()/4;
                    const bool encoded=std::binary_search(
                        inserts.begin(),inserts.end(),i);
                    if(encoded){
                        const uint32_t imm=(w>>5)&0xffffu;
                        w=(w&~0x001fffe0u)|((imm^0xffffu)<<5);
                    }else if(!isPatch(off)){
                        // Recompute internal branch immediates
                        // for the insertions they cross.
                        int64_t target=-1;
                        int immBits=0,immShift=0;
                        bool isAdr=false;
                        if((w>>26)==0x05||(w>>26)==0x25){
                            target=(int64_t)off+
                                signExt(w&0x3ffffffu,26)*4;
                            immBits=26;immShift=0;
                        }else if(((w>>24)==0x54&&!(w&0x10u))||
                                 ((w>>24)&0x7eu)==0x34){
                            target=(int64_t)off+
                                signExt((w>>5)&0x7ffffu,19)*4;
                            immBits=19;immShift=5;
                        }else if(((w>>24)&0x7eu)==0x36){
                            target=(int64_t)off+
                                signExt((w>>5)&0x3fffu,14)*4;
                            immBits=14;immShift=5;
                        }else if((w&0x1f000000u)==0x10000000u&&
                                 !(w&0x80000000u)){
                            const uint32_t imm21=
                                ((w>>5)&0x7ffffu)<<2|((w>>29)&0x3u);
                            target=(int64_t)off+signExt(imm21,21);
                            isAdr=true;
                        }else if(((w>>24)&0x3fu)==0x18||
                                 ((w>>24)&0x3fu)==0x1c){
                            target=(int64_t)off+
                                signExt((w>>5)&0x7ffffu,19)*4;
                            immBits=19;immShift=5;
                        }
                        if(target>=0&&!inserts.empty()){
                            const uint64_t tIdx=
                                (uint64_t)(target-(int64_t)f.off)/4;
                            const int64_t deltaWords=
                                (int64_t)tIdx-(int64_t)i+
                                (int64_t)insBefore(tIdx)-
                                (int64_t)insBefore(i);
                            if(isAdr){
                                const uint32_t imm21=
                                    (uint32_t)(deltaWords*4);
                                w=(w&0x9f00001fu)|
                                  ((imm21&0x3u)<<29)|
                                  (((imm21>>2)&0x7ffffu)<<5);
                            }else{
                                const uint32_t mask=
                                    ((1u<<immBits)-1u)<<immShift;
                                w=(w&~mask)|
                                  (((uint32_t)deltaWords<<immShift)&mask);
                            }
                        }
                    }
                    for(int k=0;k<4;++k)
                        newText.push_back(uint8_t(w>>(k*8)));
                    if(encoded){
                        const uint32_t rd=w&31u;
                        const uint32_t eor=
                            ((w>>31)?0xd2403c00u:0x52003c00u)|
                            (rd<<5)|rd;
                        for(int k=0;k<4;++k)
                            newText.push_back(uint8_t(eor>>(k*8)));
                        ++xorSites;
                    }
                }
                Def& def=definitions.at(f.name);
                def.off=newOff;
                def.size=newText.size()-newOff;
            }
            if(hasInitEnd){
                textWordRemap[(size_t)(initEndOff/4)]=
                    newText.size()/4;
                initEndOff=newText.size();
                for(int k=0;k<4;++k)
                    newText.push_back(
                        mergedText[(size_t)tileEnd+k]);
            }
            for(size_t pi=0;pi<pending.size();++pi){
                const uint64_t off=pending[pi].patch;
                if(off%4||off+4>mergedText.size())
                    throw Error("anti-tamper: relocation patch "
                                "outside merged .text; refusing");
                pending[pi].patch=
                    textWordRemap[(size_t)(off/4)]*4;
            }
            mergedText.swap(newText);
            antiReport.xorSites=xorSites;
            // Refresh the function table for the layout pass.
            funcs.clear();
            for(const auto& d:definitions)
                if(d.second.kind==0)
                    funcs.push_back({d.first,d.second.off,
                                     d.second.size});
            std::sort(funcs.begin(),funcs.end(),
                      [](const FnBlock& a,const FnBlock& b){
                          return a.off<b.off;});
            tileEnd=0;
            for(const auto& f:funcs)tileEnd=f.off+f.size;
        }
        // ---- Layout rotation ----
        // Function groups (a group is a fallthrough chain: a
        // function whose last instruction can complete into the
        // next one keeps that successor) rotate by one or two
        // groups (seed-derived), so every function ships at a
        // different offset than the plain layout while the
        // order locality deflate relies on mostly survives --
        // a full shuffle measured +700..1600 B deflated on the
        // template, larger rotations +35..+63 B, one/two
        // groups about +6/+5 B. Data/bss
        // globals of equal size rotate among their slots the
        // same way (alignment rechecked per slot).
        {
            struct Group{size_t begin=0,end=0;uint64_t bytes=0;};
            std::vector<Group> groups;
            for(size_t i=0;i<funcs.size();++i){
                if(groups.empty()||
                   groups.back().end!=i)
                    groups.push_back({i,i+1,funcs[i].size});
                else{
                    groups.back().end=i+1;
                    groups.back().bytes+=funcs[i].size;
                }
                const FnBlock& f=funcs[i];
                bool fallsThrough=true;
                if(f.size>=4){
                    const uint32_t last=
                        wordAt(mergedText,f.off+f.size-4);
                    if((last&0xfffffc1fu)==0xd65f0000u|| // RET
                       (last&0xfffffc1fu)==0xd61f0000u|| // BR
                       (last>>26)==0x05)                 // B
                        fallsThrough=false;
                }
                if(!fallsThrough&&i+1<funcs.size())
                    groups.push_back({i+1,i+1,0});
            }
            // Drop the empty tail group the loop may leave.
            std::vector<Group> realGroups;
            for(const auto& g:groups)
                if(g.end>g.begin)realGroups.push_back(g);
            groups.swap(realGroups);
            if(groups.size()>1){
                size_t rot=1+(size_t)(antiTamper->seed%2);
                if(rot>=groups.size())rot%=groups.size();
                if(rot==0)rot=1;
                std::vector<uint8_t> newText;
                newText.reserve(mergedText.size());
                std::vector<uint64_t> remap2(
                    mergedText.size()/4,0);
                std::vector<size_t> oldRank(funcs.size(),0);
                for(size_t i=0;i<funcs.size();++i)oldRank[i]=i;
                size_t newRank=0,moved=0;
                for(size_t gi=0;gi<groups.size();++gi){
                    const Group& g=
                        groups[(gi+rot)%groups.size()];
                    for(size_t fi=g.begin;fi<g.end;++fi){
                        const FnBlock& f=funcs[fi];
                        if(newRank!=oldRank[fi])++moved;
                        ++newRank;
                        Def& def=definitions.at(f.name);
                        const uint64_t newOff=newText.size();
                        for(uint64_t wI=0;wI<f.size/4;++wI)
                            remap2[(size_t)(f.off/4+wI)]=
                                newOff/4+wI;
                        newText.insert(
                            newText.end(),
                            mergedText.begin()+(size_t)f.off,
                            mergedText.begin()+
                                (size_t)(f.off+f.size));
                        def.off=newOff;
                    }
                }
                if(hasInitEnd){
                    remap2[(size_t)(initEndOff/4)]=
                        newText.size()/4;
                    initEndOff=newText.size();
                    for(int k=0;k<4;++k)
                        newText.push_back(
                            mergedText[(size_t)tileEnd+k]);
                }
                for(auto& r:pending)
                    r.patch=remap2[(size_t)(r.patch/4)]*4;
                for(uint64_t& m:textWordRemap)
                    m=remap2[(size_t)m];
                mergedText.swap(newText);
                antiReport.layoutMoved=moved;
            }
            // Data/bss slot rotation within equal-size groups.
            size_t dataMoved=0;
            for(int kind=1;kind<=2;++kind){
                // Any overlapping range in this kind (an alias
                // into another global's bytes) disables the
                // rotation for the whole kind: moving one
                // owner's bytes would corrupt the alias.
                {
                    std::vector<std::pair<uint64_t,uint64_t>> ranges;
                    for(const auto& d:definitions)
                        if(int(d.second.kind)==kind&&
                           d.second.size>0)
                            ranges.push_back(
                                {d.second.off,
                                 d.second.off+d.second.size});
                    std::sort(ranges.begin(),ranges.end());
                    bool anyOverlap=false;
                    for(size_t i=1;i<ranges.size();++i)
                        if(ranges[i].first<ranges[i-1].second)
                            anyOverlap=true;
                    if(anyOverlap)continue;
                }
                std::map<uint64_t,std::vector<std::string>> bySize;
                for(const auto& d:definitions)
                    if(int(d.second.kind)==kind&&d.second.size>0)
                        bySize[d.second.size].push_back(d.first);
                for(auto& kv:bySize){
                    std::vector<std::string>& names=kv.second;
                    if(names.size()<2)continue;
                    std::sort(names.begin(),names.end(),
                              [&](const std::string& a,
                                  const std::string& b){
                                  return definitions.at(a).off<
                                         definitions.at(b).off;
                              });
                    // Overlapping ranges (aliases) do not rotate.
                    bool overlap=false;
                    for(size_t i=1;i<names.size();++i){
                        const Def& prev=
                            definitions.at(names[i-1]);
                        const Def& cur=definitions.at(names[i]);
                        if(cur.off<prev.off+prev.size)
                            overlap=true;
                    }
                    if(overlap)continue;
                    size_t rot=1+(size_t)(antiTamper->seed%
                                          (names.size()-1));
                    std::vector<uint64_t> slots;
                    for(const auto& n:names)
                        slots.push_back(definitions.at(n).off);
                    bool alignOk=true;
                    for(size_t i=0;i<names.size();++i){
                        const uint64_t oldOff=slots[i];
                        const uint64_t newOff=
                            slots[(i+rot)%names.size()];
                        uint64_t align=16;
                        if(oldOff>0){
                            const uint64_t low=
                                oldOff&(~oldOff+1);
                            if(low<align)align=low;
                        }
                        if(align>1&&newOff%align)alignOk=false;
                    }
                    if(!alignOk)continue;
                    if(kind==1){
                        std::vector<uint8_t> bytes=mergedData;
                        for(size_t i=0;i<names.size();++i){
                            const uint64_t oldOff=slots[i];
                            const uint64_t newOff=
                                slots[(i+rot)%names.size()];
                            if(oldOff+kv.first>mergedData.size()||
                               newOff+kv.first>bytes.size()){
                                alignOk=false;break;
                            }
                            std::copy(
                                mergedData.begin()+(size_t)oldOff,
                                mergedData.begin()+
                                    (size_t)(oldOff+kv.first),
                                bytes.begin()+(size_t)newOff);
                        }
                        if(!alignOk)continue;
                        // Data-relocation slots ride their owner.
                        // Slots are offset-sorted (names were
                        // sorted by offset above), so the
                        // owning slot is a binary search
                        // (perf-energy7-joint).
                        for(auto& r:mergedDataRelocs){
                            const size_t i=(size_t)(std::upper_bound(
                                slots.begin(),slots.end(),r.offset)-
                                slots.begin());
                            if(i==0)continue;
                            const uint64_t oldOff=slots[i-1];
                            if(r.offset<oldOff+kv.first)
                                r.offset=
                                    slots[(i-1+rot)%names.size()]+
                                    (r.offset-oldOff);
                        }
                        mergedData.swap(bytes);
                    }
                    for(size_t i=0;i<names.size();++i){
                        Def& def=definitions.at(names[i]);
                        const uint64_t newOff=
                            slots[(i+rot)%names.size()];
                        if(newOff!=def.off)++dataMoved;
                        def.off=newOff;
                    }
                }
            }
            antiReport.dataMoved=dataMoved;
        }
        linkTimer.mark("anti-tamper");
    }
    SoDynSpec spec;spec.soname=sonameIn.empty()?baseNameOf(output):sonameIn;spec.needed=needed;spec.stripSymtab=stripSymtab;
    spec.data=mergedData;spec.dataRelocs=mergedDataRelocs;spec.rodata=mergedRodata;spec.bssSize=mergedBss;
    spec.rodataAlign=maxRodataAlign;
    spec.tlsAlign=maxTlsAlign;
    // v0.23.52-dev: the merged thread-local block. .tbss starts at the first
    // block-aligned offset past the merged .tdata, which the writer recomputes
    // from these two sizes — an object's own .tbss offsets already sit past its
    // .tdata, so nothing here is added twice.
    spec.tls=mergedTls;spec.tbssSize=mergedTbss;
    std::unordered_set<std::string_view> defFuncs,defObjs,impF,impO,impT,funcAddrSeen;
    for(const auto& d:definitions){
        if(d.second.kind==0){defFuncs.insert(d.first);spec.exports.push_back({d.first,d.second.off,d.second.size});}
        else{defObjs.insert(d.first);spec.globals.push_back({d.first,int(d.second.kind),d.second.off,d.second.size});}
    }
    if(hasInitEnd){defFuncs.insert("__aster_init_end");spec.exports.push_back({std::string("__aster_init_end"),initEndOff,4});}
    {auto it=definitions.find(firstInit);if(it!=definitions.end())spec.initOffset=(int64_t)it->second.off;}
    for(const auto& r:pending){
        if(r.type==283){
            if(r.symbol=="__aster_init_end")continue;
            if(defFuncs.count(r.symbol))continue;
            // v0.23.81-dev (ELF-P2-2): a call to a name this link defines as
            // data is a kind conflict between TUs, not an import. Emitting
            // an UND FUNC .dynsym entry for a name already defined as OBJECT
            // would corrupt the table, so refuse it loudly instead.
            if(defObjs.count(r.symbol))throw Error("symbol '"+r.symbol+"' is defined as a global but called as a function");
            if(impF.insert(r.symbol).second)spec.importFuncs.push_back(r.symbol);
        } else {
            if(r.symbol.compare(0,12,"__aster_gat_")!=0)throw Error("PIC object relocation references unexpected symbol: "+r.symbol);
            const std::string_view src=std::string_view(r.symbol).substr(12);
            // v0.23.52-dev: a thread-local's slot is the GAT of `__aster_tls_<name>`,
            // so the name a definition was recorded under is one prefix shorter.
            const std::string_view base=(src.compare(0,12,"__aster_tls_")==0)?src.substr(12):src;
            if(defObjs.count(base))continue;
            // v0.23.81-dev (H-2): a defined function's address (a callback
            // table entry) is a RELATIVE GOT slot, not a GLOB_DAT import —
            // the same classification buildSoFromSource already applies, and
            // writeSharedObjectDyn already consumes funcAddrRefs that way.
            // Without this the link-so .so carried an UND OBJECT duplicate of
            // every such function and a GLOB_DAT self-reference to it.
            if(defFuncs.count(base)){ if(funcAddrSeen.insert(base).second) spec.funcAddrRefs.emplace_back(base); continue; }
            // An undefined __aster_tls_<name> slot is an
            // imported thread-local (@外部变量 线程局部=真):
            // TLSDESC descriptor + undefined STT_TLS, never a
            // GLOB_DAT object (the loader would bind the
            // descriptor address itself as the variable).
            if(src.compare(0,12,"__aster_tls_")==0){
                if(impT.insert(base).second)spec.importTlsObjects.emplace_back(base);
                continue;
            }
            if(impO.insert(base).second)spec.importObjects.emplace_back(base);
        }
    }
    // P5c: a data-relocation target this link does not define is an
    // object import (ABS64 against its dynsym entry).
    for(const auto& r:mergedDataRelocs){
        if(defFuncs.count(r.symbol)||defObjs.count(r.symbol))continue;
        if(impO.insert(r.symbol).second)spec.importObjects.push_back(r.symbol);
    }
    if(exportOnly){
        // Export restriction (deep-gc): only the named defined
        // symbols enter .dynsym; the rest are hidden. A named
        // symbol this link does not define is a caller bug (the
        // platform would look it up and not find it), so fail
        // closed naming it instead of shipping without it.
        std::set<std::string> want(exportOnly->begin(),exportOnly->end());
        std::vector<SoExport> keptExports;
        for(const auto& e:spec.exports){
            if(want.count(e.name))keptExports.push_back(e);
            else spec.hiddenFuncs.push_back(e);
        }
        spec.exports=std::move(keptExports);
        spec.restrictGlobals=true;
        spec.relaxGot=true;
        for(const auto& g:spec.globals)
            if(want.count(g.name))spec.exportedGlobals.insert(g.name);
        std::set<std::string> defined;
        for(const auto& e:spec.exports)defined.insert(e.name);
        for(const auto& e:spec.hiddenFuncs)defined.insert(e.name);
        for(const auto& g:spec.globals)defined.insert(g.name);
        for(const auto& name:want)
            if(!defined.count(name))
                throw Error("export restriction names symbol '"+name+
                            "' which this link does not define; "
                            "refusing to ship without the export");
    }
    if(spec.exports.empty())throw Error("shared object must export at least one function");
    // v0.23.82-dev: auto-emit DT_NEEDED for extern NDK/system imports, the
    // same derivation buildSoFromSource already applies. Without it a
    // project-mode APK's .so carried 0 DT_NEEDED while its PLT/GOT stubs
    // referenced liblog/libandroid/libc/libm, so validate_apk.py [3b]
    // refused the package (UND imports with no DT_NEEDED) and the on-device
    // linker could not resolve them at dlopen() time. User-supplied
    // --needed entries are preserved and de-duplicated.
    {
        std::set<std::string> have(spec.needed.begin(), spec.needed.end());
        auto addNeeded=[&](const std::string& lib){ if(have.insert(lib).second) spec.needed.push_back(lib); };
        // @外部函数 declared library names override the
        // ndkLibraryFor derivation per symbol (explicit-needed
        // channel for arbitrary library names).
        auto libraryFor=[&](const std::string& s){
            auto it=importLibraries.find(s);
            return it!=importLibraries.end()?it->second:ndkLibraryFor(s);
        };
        for (const auto& s : spec.importFuncs) addNeeded(libraryFor(s));
        for (const auto& s : spec.importObjects) addNeeded(libraryFor(s));
        for (const auto& s : spec.importTlsObjects) addNeeded(libraryFor(s));
    }
    for(const auto& f:debugLineFixups)dbgPatchAddress(mergedDebugLine,f.first,pageSize+f.second);
    spec.debugLine=mergedDebugLine;
    // v0.23.32-dev: the same units, still holding zeroes; the addresses are
    // filled in where the segment addresses are decided.
    spec.debugInfo=mergedDebugInfo;spec.debugAbbrev=mergedDebugAbbrev;spec.debugInfoPatches=debugInfoFixups;
    // v0.23.33-dev: the unwind table, reassembled in the same way. The CIE
    // travels once; every FDE is rebuilt around its function's name, and the
    // displacement inside it stays a placeholder for the writer to fill.
    std::vector<uint8_t> mergedEhFrame;
    std::vector<EhFrameBlob::Patch> ehPatches;
    std::vector<std::pair<std::string,uint64_t>> ehFdes;
    if(!ehEntries.empty()){
        mergedEhFrame.insert(mergedEhFrame.end(),ehCie.begin(),ehCie.end());
        for(const auto& e:ehEntries){
            std::string sym=e.symbol;
            // A second object's initializer was renamed to keep the two apart,
            // so its FDE has to ask for the name the link actually defined.
            if(sym==kInitSymbol){auto it=initNameByInput.find(e.inputIndex);if(it!=initNameByInput.end())sym=it->second;}
            auto di=definitions.find(sym);
            if(di==definitions.end()||di->second.kind!=0)continue;   // not a function this link defined
            const uint64_t entryStart=mergedEhFrame.size();
            std::vector<uint8_t> body;
            ehPut32(body,uint32_t(entryStart+4));       // back to the CIE, which starts the section
            const uint64_t patchAt=mergedEhFrame.size()+4+body.size();
            ehPut32(body,0);                            // initial_location: a displacement, patched
            ehPut32(body,(uint32_t)e.range);
            body.insert(body.end(),e.cfi.begin(),e.cfi.end());
            while(body.size()%4u!=0)body.push_back(0x00);
            ehPut32(mergedEhFrame,(uint32_t)body.size());
            mergedEhFrame.insert(mergedEhFrame.end(),body.begin(),body.end());
            ehPatches.push_back({patchAt,sym,e.addend});
            ehFdes.push_back({sym,entryStart});
        }
        if(ehFdes.empty())mergedEhFrame.clear();
    }
    spec.ehFrame=mergedEhFrame;spec.ehFramePatches=ehPatches;spec.ehFrameFdes=ehFdes;
    // R8 compact layout for the release shape only (export
    // restriction + strip, no debug/eh_frame): the build-t-apk
    // package .so. Inspection shapes (--export-all/--no-strip)
    // and every other link keep the historical layout.
    spec.compactLayout=compactLayoutAllowed&&exportOnly&&stripSymtab&&
        mergedDebugLine.empty()&&mergedDebugInfo.empty()&&
        mergedEhFrame.empty();
    if(antiTamper){
        spec.antiTamperEnabled=antiTamper->enabled;
        spec.antiTamperSeed=antiTamper->seed;
        spec.antiXorSites=antiReport.xorSites;
        spec.antiLayoutMoved=antiReport.layoutMoved;
        spec.antiDataMoved=antiReport.dataMoved;
        spec.mappingRequested=antiTamper->mapping;
        spec.mappingFormal=antiTamper->formal;
        spec.mappingOriginal=mappingOriginal;
        antiReport.seed=antiTamper->seed;
    }
    for(const auto& site:gcStats.weakNopSites)
        if(site.first<textBases.size()){
            uint64_t off=textBases[site.first]+site.second;
            // Weak-NOP sites are named in pre-transform merged
            // coordinates; anti-tamper remaps them with the
            // rest of the text.
            if(!textWordRemap.empty()&&off%4==0&&
               off/4<textWordRemap.size())
                off=textWordRemap[(size_t)(off/4)]*4;
            spec.removableNops.push_back(off);
        }
    linkTimer.mark("merge");
    const size_t compacted=writeSharedObjectDyn(output,mergedText,pending,spec,pageSize,&antiReport);
    linkTimer.mark("write-so");
    if(gcReport){
        gcReport->compactedNops=compacted;
        gcReport->anti=antiReport;
    }
    if(verbose&&compacted)
        std::cout<<"aster: verbose: link-so: NOP compaction removed "<<compacted
                 <<" dead instruction(s) from .text\n"<<std::flush;
    std::cout<<"Aster v"<<kVersion<<": linked "<<inputs.size()<<" AArch64 ET_REL PIC object(s) into shared object ("<<spec.exports.size()<<" exports, "
        <<spec.importFuncs.size()<<" PLT function imports, "<<spec.importObjects.size()<<" GOT data imports, "<<spec.needed.size()<<" DT_NEEDED, SONAME "<<spec.soname<<"): "<<output<<"\n"<<std::flush;
}

// Static-PIE self-relocation entry stub. A static PIE has no
// interpreter to apply .rela.dyn, so the entry point first walks
// its own PT_DYNAMIC (found via the ELF header at the load base,
// derived from the stub's own PC minus its link-time vaddr) and
// applies every R_AARCH64_RELATIVE entry: *(bias+offset) =
// bias+addend. It then branches to the real entry. Only x0-x10
// are touched; the stack (argc/argv) and x29/x30 pass through
// untouched, exactly as _start expects them. Applying the entries
// is idempotent, so the same table is safe under an interpreter.
static uint64_t appendSelfRelocStub(std::vector<uint8_t>& text,uint64_t stubVaddr,uint64_t entryOffset){
    while(text.size()%4u!=0)text.push_back(0);
    const uint64_t stubOff=text.size();
    std::vector<uint32_t> code;
    std::map<std::string,size_t> label;
    struct Branch{size_t at;std::string to;int kind;}; // 0=b.cond(low4=cond) 1=cbz32 2=cbz64 3=b
    std::vector<Branch> branches;
    auto emit=[&](uint32_t w){code.push_back(w);};
    auto mark=[&](const char* name){label[name]=code.size();};
    auto bcond=[&](uint32_t cond,const char* to){branches.push_back({code.size(),to,0});emit(0x54000000u|cond);};
    auto cbz32=[&](uint32_t rt,const char* to){branches.push_back({code.size(),to,1});emit(0x34000000u|rt);};
    auto cbz64=[&](uint32_t rt,const char* to){branches.push_back({code.size(),to,2});emit(0xB4000000u|rt);};
    auto balways=[&](const char* to){branches.push_back({code.size(),to,3});emit(0x14000000u);};
    emit(0x10000009u);                                   // adr x9, stub
    emit(0xD280000Au|uint32_t((stubVaddr&0xffffu)<<5));  // movz x10, stubVaddr[15:0]
    for(int s=16;s<64;s+=16){
        const uint64_t chunk=(stubVaddr>>s)&0xffffu;
        if(chunk)emit(0xF280000Au|uint32_t(s/16)<<21|uint32_t(chunk<<5)); // movk x10
    }
    emit(0xEB0A0129u);                                   // sub x9, x9, x10  ; load bias
    emit(0xD2800003u);                                   // movz x3, #0      ; DT_RELA value
    emit(0xD2800004u);                                   // movz x4, #0      ; DT_RELASZ value
    emit(0xF9401120u);                                   // ldr x0, [x9, #32]  ; e_phoff
    emit(0x8B090000u);                                   // add x0, x0, x9
    emit(0x79407121u);                                   // ldrh w1, [x9, #56] ; e_phnum
    mark("ph_loop");
    cbz32(1,"done_scan");
    emit(0xB9400002u);                                   // ldr w2, [x0]     ; p_type
    emit(0x7100085Fu);                                   // cmp w2, #2       ; PT_DYNAMIC
    bcond(0,"ph_found");                                 // b.eq
    emit(0x9100E000u);                                   // add x0, x0, #56
    emit(0x51000421u);                                   // sub w1, w1, #1
    balways("ph_loop");
    mark("ph_found");
    emit(0xF9400800u);                                   // ldr x0, [x0, #16] ; p_vaddr
    emit(0x8B090000u);                                   // add x0, x0, x9
    mark("dyn_loop");
    emit(0xF9400002u);                                   // ldr x2, [x0]     ; d_tag
    cbz64(2,"done_scan");                                // DT_NULL
    emit(0xF1001C5Fu);                                   // cmp x2, #7       ; DT_RELA
    bcond(0,"dyn_rela");
    emit(0xF100205Fu);                                   // cmp x2, #8       ; DT_RELASZ
    bcond(0,"dyn_relasz");
    balways("dyn_next");
    mark("dyn_rela");
    emit(0xF9400403u);                                   // ldr x3, [x0, #8]
    balways("dyn_next");
    mark("dyn_relasz");
    emit(0xF9400404u);                                   // ldr x4, [x0, #8]
    mark("dyn_next");
    emit(0x91004000u);                                   // add x0, x0, #16
    balways("dyn_loop");
    mark("done_scan");
    cbz64(4,"done");
    emit(0x8B090063u);                                   // add x3, x3, x9   ; rela table
    emit(0x8B040064u);                                   // add x4, x3, x4   ; end
    mark("rela_loop");
    emit(0xEB04007Fu);                                   // cmp x3, x4
    bcond(2,"done");                                     // b.hs
    emit(0xF9400065u);                                   // ldr x5, [x3]     ; r_offset
    emit(0xB9400866u);                                   // ldr w6, [x3, #8] ; r_type
    emit(0x71100CDFu);                                   // cmp w6, #1027    ; R_AARCH64_RELATIVE
    bcond(1,"rela_skip");                                // b.ne
    emit(0xF9400867u);                                   // ldr x7, [x3, #16]; r_addend
    emit(0x8B0900E7u);                                   // add x7, x7, x9
    emit(0x8B0900A5u);                                   // add x5, x5, x9
    emit(0xF90000A7u);                                   // str x7, [x5]
    mark("rela_skip");
    emit(0x91006063u);                                   // add x3, x3, #24
    balways("rela_loop");
    mark("done");
    { // b entryOffset (absolute text offset, may be far behind)
        const int64_t diff=(int64_t)entryOffset-(int64_t)(stubOff+code.size()*4);
        if((diff>>2)<-(1<<25)||(diff>>2)>=(1<<25))
            throw Error("internal error: self-relocation stub branch to entry is out of range");
        emit(0x14000000u|(uint32_t(diff>>2)&0x3ffffffu));
    }
    for(const auto& b:branches){
        const int64_t diff=(int64_t)label.at(b.to)-(int64_t)b.at;
        if(b.kind==3){
            if(diff<-(1<<25)||diff>=(1<<25))throw Error("internal error: self-relocation stub branch out of range");
            code[b.at]|=uint32_t(diff)&0x3ffffffu;
        }else{
            if(diff<-(1<<18)||diff>=(1<<18))throw Error("internal error: self-relocation stub branch out of range");
            code[b.at]|=(uint32_t(diff)&0x7ffffu)<<5;
        }
    }
    for(uint32_t w:code)for(int k=0;k<4;++k)text.push_back(uint8_t(w>>(8*k)));
    return stubOff;
}

// Link one or more ET_REL objects. base 0x400000 / etype 2 (ET_EXEC) is the v0.13.1/v0.14.0
// fixed-address behaviour; base 0 / etype 3 (ET_DYN) produces a static PIE whose virtual
// addresses equal file offsets and whose entry point is a plain offset from that base.
void linkObjects(const std::vector<std::string>& inputs,const std::string& output,uint64_t base,uint16_t etype,
                  // v0.23.54-dev: page size for the loadable segments (see writeElfBytes
                  // for the Android 16 KB reasoning). Default 4096 keeps bytes identical.
                  uint64_t pageSize,bool gcSections,bool verbose,
                  const std::vector<std::string>& gcKeep,
                  const std::vector<std::string>& gcWeak,
                  const std::string& interp,bool dynamicPie,
                  const std::map<std::string,std::string>& importLibraries,
                  const std::map<std::string,uint64_t>& importObjectSizes,
                  const std::map<std::string,uint64_t>& importTlsSizes){
    if(base%pageSize)throw Error("internal error: link base must be page aligned");
    if((!interp.empty()||dynamicPie)&&(etype!=3||base!=0))
        throw Error("internal error: a dynamic PIE requires an ET_DYN link at base 0");
    if(inputs.empty())throw Error("link-obj requires at least one input object");
    std::vector<uint8_t> mergedText,mergedData,mergedRodata;uint64_t mergedBss=0;
    // v0.23.51-dev: the thread-local block — one copy per thread, placed in a
    // PT_TLS segment. Every input object's .tdata is concatenated in link order.
    // An interpreter-loaded ARM64 PIE is loaded by bionic on Android, which
    // refuses a PT_TLS segment aligned below 64 bytes ("TLS segment is
    // underaligned: alignment is 16, needs to be at least 64 for ARM64").
    // Raise the layout floor before tlsVaddr is computed so p_align, the
    // segment address/offset, and .tdata/.tbss sh_addralign all agree.
    std::vector<uint8_t> mergedTls;uint64_t maxTlsAlign=interp.empty()?16:64,mergedTbss=0;
    // -g: each input object carries its own DWARF line program, so they are
    // concatenated (one unit per object) and every address in each is then
    // raised to that object's final text virtual address.
    std::vector<uint8_t> mergedDebugLine;
    std::vector<std::pair<uint64_t,uint64_t>> debugLineFixups; // (offset in mergedDebugLine, object text offset)
    // v0.23.32-dev: the same two ideas for .debug_info — concatenated units,
    // each address rewritten once the image has addresses.
    std::vector<uint8_t> mergedDebugInfo,mergedDebugAbbrev;
    std::vector<DebugInfoBlob::Patch> debugInfoFixups;
    // v0.23.33-dev: the unwind tables, which a link cannot simply concatenate —
    // an FDE says where its function is with a displacement from itself, so
    // every one has to be re-emitted once the image has addresses. The CIE
    // travels once; each FDE is rebuilt from its function's address and the CFI
    // program, which no address can change.
    std::vector<uint8_t> ehCie;
    struct EhEntry { std::string symbol; int64_t addend=0; uint64_t range=0; std::vector<uint8_t> cfi; size_t inputIndex=0; };
    std::vector<EhEntry> ehEntries;
    struct Def{uint64_t off;uint32_t kind;uint64_t size;}; // 0 = .text, 1 = .data, 2 = .bss, 3 = .rodata, 4 = .tls
    std::map<std::string,Def> definitions;
    std::vector<LinkPending> pending;uint64_t entryOffset=0;size_t startCount=0;size_t entryInput=0;uint64_t maxAlign=4;
    std::vector<DataReloc> mergedDataRelocs;
    uint64_t maxDataAlign=4,maxBssAlign=4;
    uint64_t maxRodataAlign=1;
    std::map<size_t,std::string> initNameByInput;
    // v0.23.77-dev (audit A-21): symbol -> input that defines it, and the
    // symbols each input's run-time initializer touches.
    std::map<std::string,size_t> ownerOf;
    std::map<size_t,std::set<std::string>> initRefs;
    // v0.23.77-dev (audit A-25): a compiler-generated string blob is private to
    // the object that carries it — its name is a per-file counter, so two
    // objects that both embed a literal each define `__aster_string_0`. The name
    // is made per-input here, before the definitions map (and its duplicate
    // check) ever sees it; the cross-references below use the same remap.
    auto remapPrivateStringSymbol=[](const std::string& name,size_t inputIndex){
        const std::string direct="__aster_string_";
        const std::string got="__aster_gat___aster_string_";
        if(name=="__aster_empty_string")return std::string("__aster_empty_string_obj")+std::to_string(inputIndex);
        if(name.compare(0,got.size(),got)==0)return std::string("__aster_gat___aster_string_obj")+std::to_string(inputIndex)+"_"+name.substr(got.size());
        if(name.compare(0,direct.size(),direct)==0)return std::string("__aster_string_obj")+std::to_string(inputIndex)+"_"+name.substr(direct.size());
        return name;
    };
    std::vector<ParsedObject> parsedObjects;
    parsedObjects.reserve(inputs.size());
    for(const auto& input:inputs)parsedObjects.push_back(parseObject(input));
    if(gcSections){
        std::vector<std::string> roots={"_start"};
        roots.insert(roots.end(),gcKeep.begin(),gcKeep.end());
        const std::set<std::string> weakSet(gcWeak.begin(),gcWeak.end());
        const GcStats gcStats=pruneUnreachableFunctions(parsedObjects,roots,weakSet);
        if(verbose){
            if(gcStats.skipped)
                std::cout<<"aster: verbose: link: gc-sections skipped ("<<(gcStats.skipReason.empty()?"nothing pruned":gcStats.skipReason)<<")\n"<<std::flush;
            else
                std::cout<<"aster: verbose: link: gc-sections kept "<<gcStats.functionsKept<<"/"<<gcStats.functionsTotal
                         <<" functions ("<<gcStats.textBytesKept<<"/"<<gcStats.textBytesTotal<<" .text bytes) and "
                         <<gcStats.dataKept<<"/"<<gcStats.dataTotal<<" data objects ("
                         <<gcStats.dataBytesKept<<"/"<<gcStats.dataBytesTotal<<" file bytes, "
                         <<gcStats.bssBytesKept<<"/"<<gcStats.bssBytesTotal<<" bss bytes)\n"<<std::flush;
            if(!gcStats.weakPrunedNames.empty()){
                std::cout<<"aster: verbose: link: weak-pruned "
                         <<gcStats.weakPrunedNames.size()<<" symbol(s):";
                for(const auto& n:gcStats.weakPrunedNames)std::cout<<" "<<n;
                std::cout<<"\n"<<std::flush;
            }
        }
    }
    for(size_t i=0;i<inputs.size();++i){const std::string& input=inputs[i];const ParsedObject& obj=parsedObjects[i];
        // v0.23.79-dev (D-03): only a data symbol can be the subject of the A-21
        // order rule; a function definition is not global state an initializer reads.
        for(const auto& s:obj.symbols)if(s.shndx!=0&&!s.name.empty()&&(s.info&0xfu)!=2)ownerOf.emplace(remapPrivateStringSymbol(s.name,i),i);
        {
            uint64_t initLo=0,initHi=0;bool haveInit=false;
            for(const auto& s:obj.symbols)if(s.name==kInitSymbol&&s.shndx!=0){initLo=s.value;initHi=s.value+s.size;haveInit=true;}
            // v0.23.79-dev (D-03): a direct CALL26 is a call, not a read of another
            // object's global. Keep address/data relocations (275/277/GAT).
            if(haveInit)for(const auto& r:obj.relocs)if(r.offset>=initLo&&r.offset<initHi&&r.type!=283){
                std::string sym=r.symbol;
                if(sym.compare(0,12,"__aster_gat_")==0)sym=sym.substr(12);
                initRefs[i].insert(sym);
            }
        }
        while(obj.dataAlign>1&&mergedData.size()%obj.dataAlign)mergedData.push_back(0);
        while(obj.bssAlign>1&&mergedBss%obj.bssAlign)++mergedBss;
        while(obj.rodataAlign>1&&mergedRodata.size()%obj.rodataAlign)mergedRodata.push_back(0);
        // v0.23.52-dev: the offset this object's thread-local block starts at in
        // the merged block, computed *before* the symbol loop reads it. The
        // alignment padding has to be part of the base: it used to be applied
        // after the symbols had already been offset against the unpadded size,
        // so a second object whose block needed stricter alignment than the
        // first placed every one of its thread-locals too low.
        while(obj.tdataAlign>1&&mergedTls.size()%obj.tdataAlign)mergedTls.push_back(0);
        // v0.23.77-dev (audit A-17): a thread-local's offset is its place in the
        // merged TLS block, so each input's .tbss has to start on a boundary its
        // own alignment asks for — exactly what .tdata above does. Without this
        // a 4-byte object followed by an 8-byte one put the u64 at offset 4:
        // legal for LDR, a fault for LDAXR/STLXR, and not the alignment the ABI
        // promises a `tls let x: u64`. The section base alone was aligned.
        while(obj.tbssAlign>1&&mergedTbss%obj.tbssAlign)++mergedTbss;
        const uint64_t tlsBase=mergedTls.size();
        uint64_t textBase=mergedText.size(),dataBase=mergedData.size(),bssBase=mergedBss,rodataBase=mergedRodata.size();
        for(const auto& s:obj.symbols){if((s.info>>4)!=1||s.name.empty()||s.shndx==0)continue;Def def{};
            if(s.shndx==(uint16_t)obj.textIndex){def.kind=0;def.off=textBase+s.value;def.size=s.size;}
            else if(obj.dataIndex>=0&&s.shndx==(uint16_t)obj.dataIndex){def.kind=1;def.off=dataBase+s.value;def.size=s.size;}
            else if(obj.bssIndex>=0&&s.shndx==(uint16_t)obj.bssIndex){def.kind=2;def.off=bssBase+s.value;def.size=s.size;}
            else if(obj.rodataIndex>=0&&s.shndx==(uint16_t)obj.rodataIndex){def.kind=3;def.off=rodataBase+s.value;def.size=s.size;}
            else if(obj.tlsIndex>=0&&s.shndx==(uint16_t)obj.tlsIndex){def.kind=4;def.off=tlsBase+s.value;def.size=s.size;}
            // v0.23.52-dev: the zero-initialized half. An object's .tbss offsets
            // are relative to its own .tbss, so what is added here is the .tbss
            // bytes merged so far — the whole .tdata part still follows every
            // object, so the block-aligned .tbss base is added after the loop.
            else if(obj.tbssIndex>=0&&s.shndx==(uint16_t)obj.tbssIndex){def.kind=5;def.off=mergedTbss+s.value;def.size=s.size;}
            else throw Error(input+": global symbol in an unsupported section: "+s.name);
            // Every object carries its own copy of the block marker. The
            // merged image has one block starting at tlsVaddr, so keep a
            // single definition at offset 0 for the main object's entry stub
            // to resolve and drop the per-object copies. parseObject checked
            // their shape. Kind 4 makes the lookup below use tlsVaddr even
            // when the block is entirely .tbss.
            if(s.name=="__aster_tls_block"){definitions.emplace("__aster_tls_block",Def{0,4,s.size});continue;}
            std::string defName=remapPrivateStringSymbol(s.name,i);
            if(defName==kInitSymbol){defName=initNameByInput.empty()?std::string(kInitSymbol):std::string(kInitSymbol)+"$"+std::to_string(initNameByInput.size());initNameByInput[i]=defName;}
            auto inserted=definitions.emplace(defName,def);if(!inserted.second)throw Error("duplicate global symbol '"+defName+"' across input objects");
            if(s.name=="_start"){
                // The entry point is an address in the merged .text image, so
                // a same-named object in .data/.bss must not be counted as one.
                if(def.kind!=0)throw Error(input+": _start must be a function defined in .text");
                ++startCount;entryOffset=textBase+s.value;entryInput=i;
            }
        }
        for(const auto& r:obj.relocs)pending.push_back({textBase+r.offset,remapPrivateStringSymbol(r.symbol,i),r.addend,r.type,i});
        for(const auto& r:obj.dataRelocs)
            mergedDataRelocs.push_back({dataBase+r.offset,remapPrivateStringSymbol(r.symbol,i),r.addend});
        if(!obj.debugLine.empty()){
            const uint64_t dlBase=mergedDebugLine.size();
            mergedDebugLine.insert(mergedDebugLine.end(),obj.debugLine.begin(),obj.debugLine.end());
            for(uint64_t site:obj.debugLinePatches)debugLineFixups.push_back({dlBase+site,textBase});
        }
        // v0.23.32-dev: one unit per object, concatenated like the line tables.
        // The abbreviation table is the same bytes for every object, so the
        // first one's copy serves the whole image. A unit's low_pc was written
        // against its own object's .text, so its addend becomes that object's
        // offset in the merged text — the same raising the line table gets.
        if(!obj.debugInfo.empty()){
            const uint64_t diBase=mergedDebugInfo.size();
            mergedDebugInfo.insert(mergedDebugInfo.end(),obj.debugInfo.begin(),obj.debugInfo.end());
            for(const auto& p:obj.debugInfoPatches)
                debugInfoFixups.push_back({diBase+p.offset,p.symbol,p.symbol==".text"?(int64_t)textBase:p.addend});
            if(mergedDebugAbbrev.empty())mergedDebugAbbrev=obj.debugAbbrev;
            else if(mergedDebugAbbrev!=obj.debugAbbrev)   // v0.23.77-dev (audit A-13)
                throw Error(input+": .debug_abbrev differs from the first input object's; rebuild every -g input with the same compiler");
            // v0.23.77-dev (audit A-12): this unit's line program starts where
            // its own .debug_line blob was appended, not at the section start.
            if(obj.hasDebugStmtList){
                const uint64_t lineOff=obj.debugLine.empty()?0:mergedDebugLine.size()-obj.debugLine.size();
                for(int k=0;k<4;++k)mergedDebugInfo[diBase+obj.debugStmtListOff+(size_t)k]=(uint8_t)(lineOff>>(8*k));
            }
        }
        if(!obj.ehFrameFdes.empty()){
            // See the shared-object link: one merged section can carry only
            // one CIE, so inputs that disagree have to be rejected, not
            // silently reattached to the first object's initial rules.
            if(ehCie.empty())ehCie=obj.ehFrameCie;
            else if(ehCie!=obj.ehFrameCie)throw Error(input+": .eh_frame CIE differs from the first input object; this link supports one CIE");
            for(const auto& f:obj.ehFrameFdes)ehEntries.push_back({f.symbol,f.addend,f.range,f.cfi,i});
        }
        mergedText.insert(mergedText.end(),obj.text.begin(),obj.text.end());
        mergedData.insert(mergedData.end(),obj.data.begin(),obj.data.end());
        mergedRodata.insert(mergedRodata.end(),obj.rodata.begin(),obj.rodata.end());
        mergedBss+=obj.bssSize;
        if(obj.dataAlign>maxAlign)maxAlign=obj.dataAlign;
        if(obj.bssAlign>maxAlign)maxAlign=obj.bssAlign;
        // v0.23.51-dev: append this object's thread-local block to the merged
        // one. The symbol loop above already offset each __aster_tls_<name>
        // against tlsBase, which includes this object's alignment padding.
        // v0.23.52-dev: .tbss contributes no bytes, only a size — it is the part
        // of the merged block that lives past p_filesz.
        if(!obj.tdata.empty()){
            if(obj.tdataAlign>maxTlsAlign)maxTlsAlign=obj.tdataAlign;
            mergedTls.insert(mergedTls.end(),obj.tdata.begin(),obj.tdata.end());
        }
        // v0.23.66-dev: .tbss's alignment counts even when there is no .tdata
        // — see the note in the other linker.
        if(obj.tbssAlign>maxTlsAlign)maxTlsAlign=obj.tbssAlign;
        mergedTbss+=obj.tbssSize;
        if(obj.dataAlign>maxDataAlign)maxDataAlign=obj.dataAlign;
        if(obj.bssAlign>maxBssAlign)maxBssAlign=obj.bssAlign;
        if(obj.rodataAlign>maxRodataAlign)maxRodataAlign=obj.rodataAlign;
    }
    // Chain per-object global initializers in input order; the last one returns to a synthesized RET.
    uint64_t initEndOff=0;bool hasInitEnd=false;
    checkInitOrder(inputs,ownerOf,initRefs,initNameByInput);   // v0.23.77-dev (audit A-21)
    if(!initNameByInput.empty()){
        std::vector<size_t> initOrder;for(const auto& kv:initNameByInput)initOrder.push_back(kv.first);
        for(size_t oi=0;oi<initOrder.size();++oi){const std::string next=(oi+1<initOrder.size())?initNameByInput[initOrder[oi+1]]:std::string("__aster_init_end");
            for(auto& pr:pending)if(pr.inputIndex==initOrder[oi]&&pr.symbol==kInitNextSymbol)pr.symbol=next;}
        initEndOff=mergedText.size();for(int k=0;k<4;++k)mergedText.push_back(uint8_t(0xd65f03c0u>>(k*8)));hasInitEnd=true; // RET
    }
    while(maxAlign>1&&mergedData.size()%maxAlign)mergedData.push_back(0);
    // v0.23.52-dev: every .tbss offset was recorded against the .tbss bytes
    // merged before it, so the merged block's .tbss base — the first
    // block-aligned offset past the whole .tdata part — is added here, once the
    // last object has been merged and that part's size is final.
    // v0.23.76-dev: linkObjects resolves kind 5 as tbssVaddr + off, and
    // tbssVaddr is already the maxTlsAlign-aligned .tbss start. Adding the
    // block base again double-counted it: with a 16-byte block the doubled
    // offset landed in zero padding and merely looked correct, but a
    // 4096-aligned block made the TLS access run past the PT_LOAD.
    if(startCount==0) throw Error("no input object defines global _start");
    if(startCount>1) throw Error("multiple input objects define global _start");
    // v0.23.81-dev (H-3/C-1): the run-time initializer chain used to be
    // entered only from the object that holds _start — its main prologue
    // calls __aster_init. When the initializers lived in another object
    // the chain was never entered, so every global that needed one stayed
    // zero and the program carried the zeros to the end without a word;
    // audit A-22 refused the link instead. Now the link synthesizes the
    // entry: an 8-byte stub at the end of .text that calls the first
    // initializer in link order (the chain already walks the rest and ends
    // at the synthesized __aster_init_end RET) and then branches to
    // _start. The stub exists only in the case A-22 used to refuse, so a
    // program that linked before keeps its exact bytes; the A-21 link-
    // order rule above still refuses an inverted initializer dependency.
    if(!initNameByInput.empty()&&!initNameByInput.count(entryInput)){
        const std::string& firstInit=initNameByInput.begin()->second;
        auto firstIt=definitions.find(firstInit);
        if(firstIt==definitions.end()||firstIt->second.kind!=0)
            throw Error("internal error: first run-time global initializer is not a function");
        while(mergedText.size()%4u!=0)mergedText.push_back(0);
        const uint64_t stubOff=mergedText.size();
        const int64_t blDiff=(int64_t)firstIt->second.off-(int64_t)stubOff;
        const int64_t bDiff=(int64_t)entryOffset-(int64_t)(stubOff+4);
        // BL/B carry a signed 26-bit immediate scaled by 4 (+-128 MiB);
        // a merged .text that far apart is not a program this link can
        // express, so refuse it loudly instead of truncating the offset.
        if((blDiff>>2)<-(1<<25)||(blDiff>>2)>=(1<<25)||(bDiff>>2)<-(1<<25)||(bDiff>>2)>=(1<<25))
            throw Error("internal error: run-time global initializer entry stub is out of branch range");
        auto put32=[&](uint32_t w){for(int k=0;k<4;++k)mergedText.push_back(uint8_t(w>>(k*8)));};
        put32(0x94000000u|((uint32_t)((blDiff>>2)&0x3ffffffu)));  // BL first __aster_init
        put32(0x14000000u|((uint32_t)((bDiff>>2)&0x3ffffffu)));   // B _start
        entryOffset=stubOff;
    }
    // Static PIE (dynamicPie, no interpreter): nobody applies
    // .rela.dyn, so entry goes through the self-relocation stub
    // first — before initializers, which may read the relocated
    // address-valued fields. With an interpreter the linker has
    // already applied them and entry stays _start.
    if(dynamicPie&&interp.empty()&&!mergedDataRelocs.empty()){
        while(mergedText.size()%4u!=0)mergedText.push_back(0);
        entryOffset=appendSelfRelocStub(mergedText,base+pageSize+mergedText.size(),entryOffset);
    }
    // Dynamic PIE imports (interpreter present): an undefined
    // function symbol referenced by a call (or addressed) is not a
    // link error — the loader binds it. Each gets a PLT stub
    // appended to .text (adrp/ldr/br through a GOT slot appended
    // to .data) and a definition pointing at the stub, so CALL26
    // and address relocations resolve exactly as for a defined
    // function; taking the address yields the stub, and calling
    // through it works. writeElfBytes emits the undefined .dynsym
    // entries, DT_NEEDED (ndkLibraryFor, the shared-object table:
    // dlopen/dlsym/dlclose/dlerror -> libdl.so) and eager
    // JUMP_SLOT relocations for the slots. Without an interpreter
    // nothing changes: undefined symbols stay the named link error
    // resolveRelocations has always reported. A program with no
    // undefined symbols (every syscall-only Linux 基本库 program)
    // appends nothing and keeps its exact bytes.
    struct PieStub{std::string name;uint64_t stubOff;uint64_t gotOff;bool object=false;uint64_t size=0;
        int tls=0;uint64_t tlsDefOff=0;int tlsKind=0;};
    std::vector<PieStub> pieStubs;
    std::vector<std::string> pieNeeded;
    if(!interp.empty()){
        std::set<std::string> undefined;
        for(const auto& r:pending){
            if(r.type!=283&&r.type!=275&&r.type!=277)continue;
            if(definitions.count(r.symbol))continue;
            if(hasInitEnd&&r.symbol=="__aster_init_end")continue;
            if(r.symbol==".text")continue;
            undefined.insert(r.symbol);
        }
        if(!undefined.empty()){
            while(mergedText.size()%4u!=0)mergedText.push_back(0);
            while(mergedData.size()%8u!=0)mergedData.push_back(0);
            if(maxDataAlign<8)maxDataAlign=8;
            if(maxAlign<8)maxAlign=8;
            for(const auto& name:undefined){
                // @外部变量: codegen addresses the variable
                // through its __aster_gat_<symbol> GOT slot in
                // this shape, so the undefined name is the slot
                // and the import is the slot itself, bound by
                // R_AARCH64_GLOB_DAT naming the OBJECT symbol.
                // No PLT stub. (COPY relocations are not
                // processed for PIEs, so copy storage cannot
                // work here.)
                const bool gatName=name.compare(0,12,"__aster_gat_")==0;
                const std::string base=gatName?name.substr(12):name;
                // Thread-local descriptor: codegen addresses a
                // thread-local through __aster_gat___aster_tls_
                // <name> in this shape. Our own variable is
                // defined as __aster_tls_<name> (kind 4/5) and
                // gets a defined STT_TLS descriptor; an imported
                // one (@外部变量 线程局部=真, in importTlsSizes)
                // gets an undefined STT_TLS descriptor plus its
                // DT_NEEDED. Anything else naming that slot is a
                // compiler bug, refused by name instead of
                // becoming a PLT stub the loader cannot bind.
                if(gatName&&base.compare(0,12,"__aster_tls_")==0){
                    const std::string tlsName=base.substr(12);
                    auto defIt=definitions.find(base);
                    if(defIt!=definitions.end()&&defIt->second.kind!=4&&defIt->second.kind!=5)
                        defIt=definitions.end();
                    auto tlsIt=importTlsSizes.find(tlsName);
                    if(defIt==definitions.end()&&tlsIt==importTlsSizes.end())
                        throw Error("internal error: thread-local descriptor for '"+tlsName+"' is neither defined in this link nor declared as an imported thread-local");
                    while(mergedData.size()%8u!=0)mergedData.push_back(0);
                    PieStub stub{tlsName,0,mergedData.size(),false,0};
                    if(defIt!=definitions.end()){
                        stub.name=base;
                        stub.tls=2;stub.tlsDefOff=defIt->second.off;
                        stub.tlsKind=int(defIt->second.kind);stub.size=defIt->second.size;
                    }else{
                        stub.tls=1;stub.size=tlsIt->second;
                    }
                    for(int b=0;b<16;++b)mergedData.push_back(0);
                    definitions.emplace(name,Def{stub.gotOff,1,16});
                    pieStubs.push_back(stub);
                    if(stub.tls==1){
                        auto libIt=importLibraries.find(tlsName);
                        const std::string lib=libIt!=importLibraries.end()
                            ?libIt->second:ndkLibraryFor(tlsName);
                        if(std::find(pieNeeded.begin(),pieNeeded.end(),lib)==pieNeeded.end())
                            pieNeeded.push_back(lib);
                    }
                    continue;
                }
                auto objIt=gatName?importObjectSizes.find(base)
                                   :importObjectSizes.end();
                if(objIt!=importObjectSizes.end()){
                    while(mergedData.size()%8u!=0)mergedData.push_back(0);
                    PieStub stub{base,0,mergedData.size(),true,objIt->second};
                    for(int b=0;b<8;++b)mergedData.push_back(0);
                    definitions.emplace(name,Def{stub.gotOff,1,8});
                    pieStubs.push_back(stub);
                    auto libIt=importLibraries.find(base);
                    const std::string lib=libIt!=importLibraries.end()
                        ?libIt->second:ndkLibraryFor(base);
                    if(std::find(pieNeeded.begin(),pieNeeded.end(),lib)==pieNeeded.end())
                        pieNeeded.push_back(lib);
                    continue;
                }
                PieStub stub{name,mergedText.size(),mergedData.size()};
                // adrp x16, GOT page / ldr x16,[x16,#lo12] / br x16;
                // the first two are patched once dataVaddr is known.
                for(int k=0;k<3;++k)
                    for(int b=0;b<4;++b)mergedText.push_back(0);
                const uint32_t br=0xd61f0200u; // BR X16
                for(int b=0;b<4;++b)
                    mergedText[stub.stubOff+8+b]=uint8_t(br>>(b*8));
                for(int b=0;b<8;++b)mergedData.push_back(0);
                definitions.emplace(name,Def{stub.stubOff,0,12});
                pieStubs.push_back(stub);
                // @外部函数 declared library name overrides the
                // ndkLibraryFor derivation (explicit-needed
                // channel); only imports that survive gc reach
                // here, so an uncalled declaration adds nothing.
                auto libIt=importLibraries.find(name);
                const std::string lib=libIt!=importLibraries.end()
                    ?libIt->second:ndkLibraryFor(name);
                if(std::find(pieNeeded.begin(),pieNeeded.end(),lib)==pieNeeded.end())
                    pieNeeded.push_back(lib);
            }
            // dlopen imports also need libc.so loaded at startup:
            // bionic refuses to dlopen libc.so into a process
            // where it is not already a dependency ("TLS symbol
            // ... using IE access model", device-verified
            // 2026-12-20 NX789J Termux — the image carries no
            // PT_TLS surplus for a dlopened libc). With libc.so
            // in DT_NEEDED the loader maps it first and dlopen
            // answers the existing handle.
            if(std::find(pieNeeded.begin(),pieNeeded.end(),
                         "libdl.so")!=pieNeeded.end()&&
               std::find(pieNeeded.begin(),pieNeeded.end(),
                         "libc.so")==pieNeeded.end())
                pieNeeded.push_back("libc.so");
        }
    }
    const uint64_t textVaddr=base+pageSize;
    const bool hasRodata=!mergedRodata.empty();
    const uint64_t rodataFileOff=hasRodata?alignUp(pageSize+mergedText.size(),pageSize):0;
    const uint64_t rodataVaddr=hasRodata?base+rodataFileOff:0;
    const uint64_t afterRodata=hasRodata?rodataFileOff+mergedRodata.size():pageSize+mergedText.size();
    uint64_t dataVaddr=0,bssVaddr=0,tlsVaddr=0;
    // v0.23.51-dev: a TLS block lives in the data PT_LOAD too, so the segment
    // exists even when there is no ordinary .data/.bss — only thread-local globals.
    // v0.23.52-dev: .tbss makes that "only thread-locals" case larger: the block
    // can now be entirely zero-initialized, with no .tdata bytes at all.
    // v0.23.76-dev: the same declared-alignment rule writeElfBytes applies.
    // The two must agree or a symbol's address would disagree with its section.
    const uint64_t dataStartAlign=std::max(pageSize,std::max(maxDataAlign,std::max(maxBssAlign,maxTlsAlign)));
    if(!mergedData.empty()||mergedBss>0||!mergedTls.empty()||mergedTbss>0){uint64_t dataFileOff=alignUp(afterRodata,dataStartAlign);dataVaddr=base+dataFileOff;bssVaddr=dataVaddr+mergedData.size();}
    // v0.23.52-dev: the block sits between .data and .bss. Keeping .bss after
    // the whole TLS block means the data PT_LOAD's file size stops at .tdata,
    // so a large .bss occupies memory only instead of padding the file.
    const bool hasTls=!mergedTls.empty()||mergedTbss>0;
    if(hasTls)tlsVaddr=alignUp(dataVaddr+mergedData.size(),maxTlsAlign);
    // .tbss starts at the first block-aligned offset past .tdata. A static image
    // has no loader to zero it: the kernel does, as the part of the PT_LOAD that
    // lies past p_filesz — which is exactly what the memsz arithmetic below asks
    // for.
    const uint64_t tbssVaddr=alignUp(tlsVaddr+mergedTls.size(),maxTlsAlign);
    const uint64_t tlsMemEnd=mergedTbss>0?tbssVaddr+mergedTbss:tlsVaddr+mergedTls.size();
    if(hasTls)bssVaddr=alignUp(tlsMemEnd,maxBssAlign<4?4:maxBssAlign);
    std::map<std::string,uint64_t> symbolVaddr;std::map<std::string,int> symbolKind;
    for(const auto& d:definitions){uint64_t a=d.second.kind==0?textVaddr+d.second.off:d.second.kind==1?dataVaddr+d.second.off:d.second.kind==3?rodataVaddr+d.second.off:d.second.kind==4?tlsVaddr+d.second.off:d.second.kind==5?tbssVaddr+d.second.off:bssVaddr+d.second.off;symbolVaddr[d.first]=a;symbolKind[d.first]=int(d.second.kind);}
    if(hasInitEnd){symbolVaddr["__aster_init_end"]=textVaddr+initEndOff;symbolKind["__aster_init_end"]=0;}
    // A unit's low_pc is written against .text, so .text needs an address here
    // too — the section symbol the object used is not a definition the link
    // carries, but its address is simply where this image's text begins.
    symbolVaddr[".text"]=textVaddr;
    // PLT stub patching, now that the GOT slots have addresses:
    // adrp x16, page(got) / ldr x16, [x16, #lo12(got)] / br x16
    // (already emitted). X16 is the intra-procedure-call scratch
    // register AAPCS64 reserves for exactly this.
    std::vector<PieImport> pieImports;
    for(const auto& stub:pieStubs){
        const uint64_t gotVaddr=dataVaddr+stub.gotOff;
        if(stub.tls){
            PieImport imp;imp.name=stub.name;imp.gotVaddr=gotVaddr;
            imp.size=stub.size;imp.tls=stub.tls;imp.tlsKind=stub.tlsKind;
            // Defined: st_value is the offset inside the
            // PT_TLS block. Kind 4 offsets already are; kind 5
            // offsets are inside the .tbss tail, which starts
            // at tbssVaddr inside the block.
            if(stub.tls==2)
                imp.tlsOffset=stub.tlsKind==5
                    ?(tbssVaddr-tlsVaddr)+stub.tlsDefOff:stub.tlsDefOff;
            pieImports.push_back(imp);
            continue;
        }
        if(stub.object){pieImports.push_back({stub.name,gotVaddr,true,stub.size});continue;}
        const uint64_t stubVaddr=textVaddr+stub.stubOff;
        const int64_t pageDelta=(int64_t)((gotVaddr&~uint64_t(0xfff))-(stubVaddr&~uint64_t(0xfff)))>>12;
        if(pageDelta<-(int64_t(1)<<20)||pageDelta>=(int64_t(1)<<20))
            throw Error("internal error: PLT stub for '"+stub.name+"' is out of ADRP range of its GOT slot");
        const uint32_t adrp=0x90000010u
            |((uint32_t(pageDelta)&3u)<<29)
            |((uint32_t(pageDelta)>>2&0x7ffffu)<<5);
        const uint32_t ldr=0xf9400210u
            |(uint32_t((gotVaddr&0xfff)/8)<<10); // LDR X16,[X16,#lo12]
        for(int b=0;b<4;++b){
            mergedText[stub.stubOff+b]=uint8_t(adrp>>(b*8));
            mergedText[stub.stubOff+4+b]=uint8_t(ldr>>(b*8));
        }
        pieImports.push_back({stub.name,gotVaddr});
    }
    // A static image (ET_EXEC at a fixed base, or a static PIE whose text is
    // PC-relative throughout) may address a function directly — this is what
    // makes `let fp: ptr = f; f(…)` work outside a shared object.
    resolveRelocations(mergedText,pending,symbolVaddr,symbolKind,textVaddr,/*funcAddrDirect=*/true,tlsVaddr);
    // P5c: address-valued .data fields. ET_EXEC has fixed addresses,
    // so the link writes them outright. A dynamic PIE (etype 3 +
    // dynamicPie) carries them as R_AARCH64_RELATIVE entries: the
    // slot's file bytes hold the link-time target and the loader
    // (interpreter, or the static PIE self-relocation stub) stores
    // bias+target. A bare static PIE without the dynamic surface
    // (build-pie) still refuses rather than emit a broken image.
    if(!mergedDataRelocs.empty()&&etype==3&&!dynamicPie)
        throw Error("address-valued aggregate fields are not supported in a static PIE (no dynamic relocations); use build-elf or build-so");
    std::vector<std::pair<uint64_t,uint64_t>> pieRelocs;
    for(const auto& r:mergedDataRelocs){
        // An address-valued field naming an import would silently
        // hold the PLT stub address under a RELATIVE relocation;
        // the true address needs an ABS64 against the undefined
        // symbol, which this writer does not emit. Fail closed.
        for(const auto& imp:pieImports)
            if(imp.name==r.symbol)
                throw Error("data relocation references imported symbol '"+r.symbol+"' (address-valued fields cannot name a dynamic import)");
        auto it=symbolVaddr.find(r.symbol);
        if(it==symbolVaddr.end())
            throw Error("data relocation references undefined symbol '"+r.symbol+"'");
        if(r.offset>mergedData.size()||mergedData.size()-r.offset<8)
            throw Error("internal error: data relocation out of bounds for '"+r.symbol+"'");
        const uint64_t v=it->second+(uint64_t)r.addend;
        for(int k=0;k<8;++k)mergedData[(size_t)r.offset+k]=uint8_t(v>>(k*8));
        if(etype==3)pieRelocs.push_back({dataVaddr+r.offset,v});
    }
    // Now that the image has addresses, fill in the ones the line programs were
    // written with placeholders for. A unit's rows are relative to its own text,
    // so each patch site gets the virtual address that object's text starts at.
    for(const auto& f:debugLineFixups)dbgPatchAddress(mergedDebugLine,f.first,textVaddr+f.second);
    // v0.23.32-dev: and the ones .debug_info wrote as zero. Unlike the line
    // table each of these names a symbol — a function, a global, or .text —
    // so it is resolved here rather than raised by a text base.
    for(const auto& p:debugInfoFixups){
        auto it=symbolVaddr.find(p.symbol);
        if(it==symbolVaddr.end())throw Error("internal error: .debug_info references a symbol the link did not define: "+p.symbol);
        dbgPatchAddress(mergedDebugInfo,p.offset,it->second+(uint64_t)p.addend);
    }
    // v0.23.33-dev: and the unwind table, rebuilt now that every function has
    // an address. A CFI program travels unchanged; only the CIE pointer and the
    // function's own displacement are written here.
    std::vector<uint8_t> mergedEhFrame;
    std::vector<std::pair<uint64_t,uint64_t>> ehFramePatches,ehFrameTable; // (field offset, address), (function start, FDE offset)
    if(!ehEntries.empty()){
        mergedEhFrame.insert(mergedEhFrame.end(),ehCie.begin(),ehCie.end());
        for(const auto& e:ehEntries){
            std::string sym=e.symbol;
            // A second object's initializer is renamed to keep the two apart,
            // so its FDE has to ask for the name the link actually defined.
            if(sym==kInitSymbol){auto it=initNameByInput.find(e.inputIndex);if(it!=initNameByInput.end())sym=it->second;}
            auto si=symbolVaddr.find(sym);
            if(si==symbolVaddr.end())continue;          // a function the link dropped: nothing to describe
            const uint64_t target=si->second+(uint64_t)e.addend;
            const uint64_t entryStart=mergedEhFrame.size();
            std::vector<uint8_t> body;
            ehPut32(body,uint32_t(entryStart+4));       // back to the CIE, which starts the section
            const uint64_t patchAt=mergedEhFrame.size()+4+body.size();
            ehPut32(body,0);                            // initial_location: a displacement, patched
            ehPut32(body,(uint32_t)e.range);
            body.insert(body.end(),e.cfi.begin(),e.cfi.end());
            while(body.size()%4u!=0)body.push_back(0x00);
            ehPut32(mergedEhFrame,(uint32_t)body.size());
            mergedEhFrame.insert(mergedEhFrame.end(),body.begin(),body.end());
            ehFramePatches.push_back({patchAt,target});
            ehFrameTable.push_back({target,entryStart});
        }
        if(ehFrameTable.empty())mergedEhFrame.clear();
    }
    // Source-level symbols for the linked image: every defined function and global with the name it
    // has in the source. The entry function is emitted under its source name `main` (the object
    // files carry it as `_start`), and the conventional ELF entry alias `_start` is kept next to it.
    // Synthetic internal routines (__aster_init, __aster_init_next, __aster_init_end) are not
    // source-level names and are left out of the source-level table.
    std::vector<OutSym> outSymbols;outSymbols.reserve(definitions.size()+1);
    for(const auto& d:definitions){
        if(d.first.compare(0,8,"__aster_")==0)continue;
        // PLT imports are not definitions of this image; their
        // undefined .dynsym entry is the truthful record.
        bool isImport=false;
        for(const auto& imp:pieImports)if(imp.name==d.first)isImport=true;
        if(isImport)continue;
        outSymbols.push_back({d.first,int(d.second.kind),d.second.off,d.second.size});
        if(d.first=="_start")outSymbols.push_back({std::string("main"),int(d.second.kind),d.second.off,d.second.size});
    }
    // v0.23.54-dev: forward the page size so writeElfBytes lays the file out
    // (text file offset, every segment .align) with the same granularity the
    // symbol addresses above were computed against — a mismatch would put the
    // text at a different address than the relocations/entry point expect.
    writeElfBytes(output,mergedText,entryOffset,mergedData,mergedBss,base,etype,outSymbols,maxDataAlign,maxBssAlign,mergedRodata,maxRodataAlign,mergedDebugLine,mergedDebugInfo,mergedDebugAbbrev,mergedEhFrame,ehFramePatches,ehFrameTable,mergedTls,tlsVaddr,maxTlsAlign,mergedTbss,pageSize,interp,pieRelocs,dynamicPie,pieImports,pieNeeded);
    size_t callCount=0;for(const auto& r:pending)if(r.type==283)++callCount;
    std::string importNote;
    if(!pieImports.empty()){
        size_t objCount=0;for(const auto& imp:pieImports)if(imp.object)++objCount;
        importNote=", "+std::to_string(pieImports.size()-objCount)+" PLT import(s)";
        if(objCount)importNote+=", "+std::to_string(objCount)+" GLOB_DAT import(s)";
        importNote+=", DT_NEEDED";
        for(const auto& lib:pieNeeded)importNote+=" "+lib;
    }
    std::cout<<"Aster v"<<kVersion<<": linked "<<inputs.size()<<" AArch64 ET_REL object(s), applied "<<pending.size()<<" relocation(s) ("<<callCount<<" CALL26) to ELF64 "<<(etype==2?"ET_EXEC":"ET_DYN")<<(interp.empty()?"":" PIE interp "+interp)<<" ("<<mergedText.size()<<" text bytes, "<<mergedRodata.size()<<" rodata bytes, "<<mergedData.size()<<" data bytes, "<<mergedBss<<" bss bytes"<<importNote<<"): "<<output<<"\n";
}

} // namespace aster
