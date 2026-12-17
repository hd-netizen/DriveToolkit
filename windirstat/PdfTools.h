// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "UtilityTools.h"
#include <thread>
#include <atomic>
namespace DriveToolkit::PdfTools
{
namespace util = DriveToolkit::Utilities;
namespace fs = std::filesystem;
inline fs::path GhostscriptPath()
{
    return util::ExecutablePath().parent_path()/L"tools"/L"ghostscript"/L"bin"/L"gswin64c.exe";
}
inline fs::path ImageWorkerPath(const fs::path& q)
{
    return q.parent_path().parent_path().parent_path()/L"pdf-images"/L"pdf-images.exe";
}
inline bool Available(const fs::path& p)
{
    const auto a=GetFileAttributesW(p.c_str()); return a!=INVALID_FILE_ATTRIBUTES && !(a&FILE_ATTRIBUTE_DIRECTORY);
}
struct Settings
{
    int mode=1, dpi=250, quality=90, mono=600, color=0, encoding=0;
    bool flattenLayers=false, flattenAnnotations=false;
    ULONGLONG targetBytes=0;
};
inline std::vector<std::wstring> Arguments(const fs::path& path, const Settings& s)
{
    if(s.mode==4) return {L"--quality",std::to_wstring(s.quality),L"--image-dpi",std::to_wstring(s.dpi),
        L"--target-bytes",std::to_wstring(s.targetBytes),path.wstring()};
    if(s.mode==6) return {L"--raster-pages",std::to_wstring(s.dpi),L"--raster-quality",std::to_wstring(s.quality),
        L"--raster-colour",s.color==2?L"gray":L"rgb",L"--raster-encoding",s.encoding==1?L"flate":L"jpeg",path.wstring()};
    if(s.mode==0||s.mode==3)
    {
        // Mode 3 is the non-rendering photo fallback: do not rebuild vector
        // drawings or flatten editable annotations merely to reduce image size.
        std::vector<std::wstring> a{L"--object-streams=generate",L"--recompress-flate",L"--compression-level=9"};
        if(s.mode==3) {
            a.push_back(L"--optimize-images");
            a.push_back(L"--jpeg-quality="+std::to_wstring(s.quality));
        }
        if(s.flattenAnnotations) a.push_back(L"--flatten-annotations=all");
        a.push_back(path.wstring()); a.push_back(L"-"); return a;
    }
    std::vector<std::wstring> a{L"-q",L"-dSAFER",L"-dBATCH",L"-dNOPAUSE",L"-dPDFSTOPONERROR",L"-sstdout=%stderr",L"-sOutputFile=%stdout"};
    if(s.mode==2)
    {
        a.push_back(s.color==2?L"-sDEVICE=pdfimage8":L"-sDEVICE=pdfimage24");
        a.push_back(L"-r"+std::to_wstring(s.dpi));
        a.push_back(s.encoding==1?L"-sCompression=Flate":L"-sCompression=JPEG");
        a.push_back(L"-dJPEGQ="+std::to_wstring(s.quality));
        a.push_back(L"-dTextAlphaBits=4"); a.push_back(L"-dGraphicsAlphaBits=4");
    }
    else
    {
        a.insert(a.end(),{L"-sDEVICE=pdfwrite",L"-dCompatibilityLevel=1.7",L"-dAutoRotatePages=/None",L"-dDetectDuplicateImages=true",L"-dCompressFonts=true",L"-dSubsetFonts=true",L"-dEmbedAllFonts=true",L"-dCompressPages=true"});
        if(s.color==1) a.push_back(L"-sColorConversionStrategy=RGB");
        if(s.color==2) a.push_back(L"-sColorConversionStrategy=Gray");
        for(const auto* type:{L"Color",L"Gray",L"Mono"})
        {
            const std::wstring name(type);
            const bool mono=name==L"Mono";
            a.push_back(L"-dDownsample"+name+L"Images=true");
            a.push_back(L"-d"+name+L"ImageResolution="+std::to_wstring(mono?s.mono:s.dpi));
            a.push_back(L"-d"+name+L"ImageDownsampleType="+(mono?std::wstring(L"/Subsample"):std::wstring(L"/Bicubic")));
            a.push_back(L"-d"+name+L"ImageDownsampleThreshold=1.5");
            if(!mono)
            {
                a.push_back(L"-dAutoFilter"+name+L"Images=false");
                a.push_back(L"-d"+name+L"ImageFilter="+(s.encoding==1?std::wstring(L"/FlateEncode"):std::wstring(L"/DCTEncode")));
            }
        }
        if(s.encoding==0)
        {
            // Distiller QFactor is inverse to the IJG JPEG quality scale; these are quality tiers, not exact equivalents.
            const auto q=s.quality>=95?L"0.10":s.quality>=90?L"0.20":s.quality>=85?L"0.30":s.quality>=75?L"0.50":s.quality>=60?L"0.75":L"1.00";
            a.push_back(L"-dPassThroughJPEGImages=false");
            a.push_back(L"-c");
            a.push_back(std::wstring(L"<< /ColorImageDict << /QFactor ")+q+L" /HSamples [1 1 1 1] /VSamples [1 1 1 1] >> /GrayImageDict << /QFactor "+q+L" >> >> setdistillerparams");
        }
        if(s.flattenLayers) { a.push_back(L"-dWantsOptionalContent=false"); a.push_back(L"-dPreserveMarkedContent=false"); }
        if(s.flattenAnnotations) a.push_back(L"-dPreserveAnnots=false");
    }
    a.push_back(L"-f"); a.push_back(path.wstring()); return a;
}
inline util::PdfResult CompressWithEngines(const fs::path& q,const fs::path& gs,const fs::path& input,const Settings& s,const std::function<bool()>& cancelled,const fs::path& folder={}, bool lockedSourceValidated=false)
{
    if(s.mode==4||s.mode==6)
    {
        const auto worker=ImageWorkerPath(q);
        if(!Available(worker)) {util::PdfResult r;r.error=L"Image compression worker missing. Extract the full portable ZIP.";return r;}
        return util::CompressPdfAdvanced(q,input,worker,Arguments(input,s),cancelled,folder,lockedSourceValidated,true);
    }
    const bool useQpdf=s.mode==0||s.mode==3;
    if(!useQpdf&&!Available(gs)) { util::PdfResult r; r.error=L"Ghostscript is missing. Extract the complete portable package."; return r; }
    return util::CompressPdfAdvanced(q,input,useQpdf?q:gs,Arguments(input,s),cancelled,folder,lockedSourceValidated);
}
inline util::PdfResult Compress(const fs::path& input,const Settings& s,const std::function<bool()>& cancelled)
{ return CompressWithEngines(util::QpdfPath(),GhostscriptPath(),input,s,cancelled); }

// The only cleanup exception is owned, newly created PDF preview scratch data.
// Track the identity of each generated file. Never enumerate/delete arbitrary paths.
struct Scratch
{
    fs::path folder;
    util::Handle directory;
    BY_HANDLE_FILE_INFORMATION identity{};
    std::vector<std::pair<fs::path,BY_HANDLE_FILE_INFORMATION>> owned;
    Scratch()
    {
        wchar_t temp[32768]{};
        const auto n=GetTempPathW(static_cast<DWORD>(std::size(temp)),temp);
        if(!n||n>=std::size(temp)) return;
        static std::atomic<unsigned> serial=0;
        auto path=fs::path(temp)/std::format(L"DriveToolkit_PDF_{}_{}_{}",util::LocalStamp(),GetCurrentProcessId(),++serial);
        if(!CreateDirectoryW(path.c_str(),nullptr)) return;
        directory.value=CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(directory.Valid()&&GetFileInformationByHandle(directory.value,&identity)&&
            !(identity.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)) folder=path;
    }
    Scratch(const Scratch&)=delete;
    Scratch& operator=(const Scratch&)=delete;
    static void Dispose(const fs::path& path,const BY_HANDLE_FILE_INFORMATION& expected,bool isDirectory) noexcept
    {
        try {
            util::Handle file(CreateFileW(path.c_str(),DELETE|FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,
                OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            BY_HANDLE_FILE_INFORMATION actual{};
            if(!file.Valid()||!GetFileInformationByHandle(file.value,&actual)||(actual.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||
                actual.dwVolumeSerialNumber!=expected.dwVolumeSerialNumber||actual.nFileIndexHigh!=expected.nFileIndexHigh||
                actual.nFileIndexLow!=expected.nFileIndexLow||
                static_cast<bool>(actual.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=isDirectory) return;
            if(!isDirectory&&!util::SameIdentity(actual,expected)) return;
            FILE_DISPOSITION_INFO disposition{TRUE};
            SetFileInformationByHandle(file.value,FileDispositionInfo,&disposition,sizeof(disposition)); // PDF_OWNED_SCRATCH_ONLY
        } catch(...) {}
    }
    void Track(const fs::path& path)
    {
        if(folder.empty()||path.empty()||path.parent_path()!=folder) return;
        util::Handle file(CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,
            OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if(file.Valid()&&GetFileInformationByHandle(file.value,&info)&&
            !(info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))) owned.emplace_back(path,info);
    }
    void Discard(const fs::path& path)
    {
        for(auto it=owned.begin();it!=owned.end();++it) if(it->first==path)
        { Dispose(it->first,it->second,false); owned.erase(it); return; }
    }
    ~Scratch()
    {
        for(const auto& item:owned) Dispose(item.first,item.second,false);
        directory.Close();
        if(!folder.empty()) Dispose(folder,identity,true);
    }
};
inline unsigned PageCountWithEngine(const fs::path&,const fs::path&,const std::function<bool()>&);

struct TargetResult
{
    util::PdfResult pdf;
    Settings actual;
    unsigned attempts=0;
    bool met=false, repaired=false;
};
inline std::vector<Settings> Trials(Settings s,ULONGLONG target)
{
    std::vector<Settings> list;
    if(s.mode==2)
    {
        // Only explicit raster mode may sacrifice text and vector editability.
        auto addRaster=[&](int dpi,int quality) {
            auto next=s;next.mode=6;next.dpi=std::min(s.dpi,dpi);
            next.quality=s.encoding==1?s.quality:std::min(s.quality,quality);
            if(std::ranges::none_of(list,[&](const Settings& x){return x.mode==next.mode&&x.dpi==next.dpi&&x.quality==next.quality;}))
                list.push_back(next);
        };
        addRaster(s.dpi,s.quality);
        if(target) {
            addRaster(200,80);addRaster(150,75);addRaster(120,65);
            addRaster(110,50);addRaster(96,45);addRaster(85,35);
            addRaster(72,30);addRaster(60,25);addRaster(48,20);addRaster(36,15);
        }
        list.push_back(s); // original Ghostscript raster fallback
        return list;
    }
    // Default colour compression edits only eligible image streams first.
    // Complex annotations, drawings and text do not need a page interpreter.
    if(s.mode==1&&s.color==0&&s.encoding==0&&!s.flattenLayers&&!s.flattenAnnotations)
    {
        auto image=s; image.mode=4; image.targetBytes=target;
        list.push_back(image);
        // The worker already packs object streams and searches internally.
        // Prefer lossless QPDF if the preserving worker fails altogether.
        auto structural=s;structural.mode=0;
        list.push_back(structural);
    }
    list.push_back(s);
    if(!target||s.mode==0) return list;
    const auto add=[&](int dpi,int quality) {
        auto next=s; next.dpi=std::min(s.dpi,dpi); next.quality=std::min(s.quality,quality);
        if(s.encoding==1) next.quality=s.quality;
        if(!std::ranges::any_of(list,[&](const Settings& x){return x.mode==next.mode&&x.dpi==next.dpi&&x.quality==next.quality;}))
            list.push_back(next);
    };
    // Prefer preserving the selected resolution first, then moderate quality at lower DPI.
    add(s.dpi,75); add(s.dpi,60);
    add(200,85); add(150,85); add(120,75); add(96,65); add(72,45);
    return list;
}
inline TargetResult Optimize(const fs::path& q,const fs::path& gs,const fs::path& input,const Settings& settings,
    ULONGLONG target,Scratch& scratch,const std::function<bool()>& cancelled,const std::function<void()>& advance)
{
    TargetResult best; best.actual=settings;
    if(scratch.folder.empty()) {best.pdf.error=L"Cannot create a private preview folder.";return best;}
    // Lock the source against modification for the whole multi-pass operation.
    util::Handle source(CreateFileW(input.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!source.Valid()) {best.pdf.error=L"Cannot lock the source PDF for preview.";return best;}
    if(util::RunQpdf(q,{L"--is-encrypted",input.wstring()},INVALID_HANDLE_VALUE,cancelled)!=2)
    {best.pdf.error=L"Encrypted or unreadable PDF. Original unchanged.";return best;}
    const auto sourceCheck=util::RunQpdf(q,{L"--check",input.wstring()},INVALID_HANDLE_VALUE,cancelled);
    if(sourceCheck!=0&&sourceCheck!=3)
    {best.pdf.error=L"Source PDF failed structural validation. Original unchanged.";return best;}
    const auto pages=PageCountWithEngine(q,input,cancelled);
    if (!pages) {best.pdf.error=cancelled()?L"Preview cancelled.":L"Cannot read PDF pages. Check the PDF and the bundled QPDF tools.";return best;}
    auto trials=Trials(settings,target);
    // A structural JPEG rewrite avoids Ghostscript's PDF interpreter and
    // pdfmark destination/annotation rewriting. Do not silently change a
    // requested colour conversion, flattening or lossless image setting.
    if(settings.mode==1&&settings.color==0&&settings.encoding==0&&
        !settings.flattenLayers&&!settings.flattenAnnotations)
    {
        auto fallback=settings; fallback.mode=3;
        trials.push_back(fallback);
        if(target) for(int quality:{75,60})
        {
            fallback.quality=std::min(settings.quality,quality);
            if(std::ranges::none_of(trials,[&](const Settings& x){return x.mode==3&&x.quality==fallback.quality;}))
                trials.push_back(fallback);
        }
    }
    bool ghostscriptFailed=false, imageWorkerFailed=false, rasterWorkerFailed=false, attemptedRepair=false;
    fs::path repairedInput;
    const auto originalSize=fs::file_size(input);
    for(const auto& trial:trials)
    {
        if(cancelled()) break;
        const bool ghostscript=trial.mode==1||trial.mode==2||trial.mode==5;
        if((ghostscriptFailed&&ghostscript)||(imageWorkerFailed&&trial.mode==4)||(rasterWorkerFailed&&trial.mode==6)) continue;
        // Once a preserving image-only trial succeeded, do not sacrifice
        // editable content in pursuit of an arbitrary size target.
        if(best.actual.mode==4&&!best.pdf.output.empty()&&trial.mode!=4) break;
        if(best.actual.mode==6&&!best.pdf.output.empty()&&trial.mode==2) break;
        auto sourcePath=ghostscript&&!repairedInput.empty()?repairedInput:input;
        auto candidate=CompressWithEngines(q,gs,sourcePath,trial,cancelled,scratch.folder,true);
        const auto track=[&](const util::PdfResult& file) {
            if(!file.partial.empty()) {scratch.Track(file.partial);scratch.Discard(file.partial);}
            if(!file.output.empty()) scratch.Track(file.output);
        };
        track(candidate);
        if(ghostscript&&!attemptedRepair&&!cancelled()&&
            (!candidate.error.empty()||candidate.output.empty()||PageCountWithEngine(q,candidate.output,cancelled)!=pages)&&
            Available(gs)&&Available(ImageWorkerPath(q)))
        {
            attemptedRepair=true;
            if(!candidate.output.empty()) scratch.Discard(candidate.output);
            const auto normalized=util::CompressPdfAdvanced(q,input,ImageWorkerPath(q),
                {L"--repair-layer-references",input.wstring()},cancelled,scratch.folder,true,true);
            track(normalized);
            if(!normalized.output.empty()&&PageCountWithEngine(q,normalized.output,cancelled)==pages)
            {
                repairedInput=normalized.output;
                auto retry=CompressWithEngines(q,gs,repairedInput,trial,cancelled,scratch.folder,true);
                track(retry);
                if(!retry.error.empty()&&!candidate.error.empty())
                    retry.error=L"Original engine diagnostic:\n"+candidate.error+L"\n\nAfter layer repair:\n"+retry.error;
                candidate=std::move(retry);
            }
            else if(!normalized.output.empty()) scratch.Discard(normalized.output);
        }
        candidate.before=originalSize;
        ++best.attempts;
        advance();
        if(!candidate.error.empty()||candidate.output.empty())
        {
            if(best.pdf.output.empty()) best.pdf.error=candidate.error;
            if(trial.mode==4) {imageWorkerFailed=true;continue;}
            if(trial.mode==6) {rasterWorkerFailed=!Available(ImageWorkerPath(q));continue;}
            if(ghostscript) {ghostscriptFailed=true;continue;}
            if(trial.mode==0&&settings.mode==1) continue;
            break;
        }
        // Reject truncated outputs even if the compressor exited successfully.
        if(PageCountWithEngine(q,candidate.output,cancelled)!=pages)
        {
            scratch.Discard(candidate.output);
            if(best.pdf.output.empty()) best.pdf.error=L"Compression returned a different page count. Original unchanged.";
            if(trial.mode==4) {imageWorkerFailed=true;continue;}
            if(trial.mode==6) {rasterWorkerFailed=!Available(ImageWorkerPath(q));continue;}
            if(ghostscript) {ghostscriptFailed=true;continue;}
            if(trial.mode==0&&settings.mode==1) continue;
            break;
        }
        const bool meets=(!target||candidate.after<=target);
        // A valid but larger image-only candidate is not useful; try the next engine.
        if((trial.mode==4||(trial.mode==0&&settings.mode==1))&&candidate.after>=candidate.before)
        {
            scratch.Discard(candidate.output);
            continue;
        }
        if(meets||best.pdf.output.empty()||candidate.after<best.pdf.after)
        {
            if(!best.pdf.output.empty()) scratch.Discard(best.pdf.output);
            best.pdf=std::move(candidate);best.actual=trial;best.met=meets;
            best.repaired=ghostscript&&!repairedInput.empty();
        }
        else scratch.Discard(candidate.output);
        if(meets) break;
    }
    // Accepted candidates have already passed independent QPDF structure
    // and page-count checks. Do not reread the final PDF a second time.
    if(cancelled()) {if(!best.pdf.output.empty()) scratch.Discard(best.pdf.output);best.pdf.output.clear();best.pdf.error=L"Preview cancelled.";}
    return best;
}
inline fs::path SavePreview(const fs::path& preview,const fs::path& original,std::wstring& error)
{
    const auto stem=original.stem().wstring()+L"_compressed_"+util::LocalStamp();
    const auto dest=original.parent_path()/(stem+L".pdf"), partial=original.parent_path()/(stem+L".partial");
    if(!CopyFileW(preview.c_str(),partial.c_str(),TRUE)) {error=util::ErrorText(GetLastError());return {};}
    if(!MoveFileExW(partial.c_str(),dest.c_str(),0)) {error=util::ErrorText(GetLastError())+L"\nPartial output: "+partial.wstring();return {};}
    return dest;
}

inline std::vector<unsigned char> Capture(const fs::path& engine,const std::vector<std::wstring>& args,
    size_t limit,const std::function<bool()>& cancelled)
{
    SECURITY_ATTRIBUTES attr{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};
    HANDLE read=nullptr,write=nullptr;
    if(!CreatePipe(&read,&write,&attr,0)) return {};
    util::Handle reader(read), writer(write);
    SetHandleInformation(reader.value,HANDLE_FLAG_INHERIT,0);
    std::vector<unsigned char> bytes; std::atomic<bool> exceeded=false;
    std::jthread drain([&]{
        try {
            unsigned char buffer[65536]; DWORD got=0;
            while(ReadFile(reader.value,buffer,sizeof(buffer),&got,nullptr)&&got)
            {
                if(bytes.size()+got>limit) { exceeded=true; break; }
                bytes.insert(bytes.end(),buffer,buffer+got);
            }
        } catch(...) { exceeded=true; }
    });
    const auto started=GetTickCount64();
    const DWORD code=util::RunQpdf(engine,args,writer.value,[&]{return cancelled()||exceeded.load()||GetTickCount64()-started>120000;});
    writer.Close();
    drain.join();
    if(code||exceeded) return {};
    return bytes;
}
inline std::vector<std::vector<unsigned char>> RenderPreviewPagesWithEngine(const fs::path& worker,const fs::path& path,unsigned count,
    const std::function<bool()>& cancelled)
{
    std::vector<std::vector<unsigned char>> pages;
    count=std::min(10u,count);
    if(!count||!Available(worker)) return pages;
    const auto bytes=Capture(worker,{L"--preview-pages",std::to_wstring(count),path.wstring()},96*1024*1024,cancelled);
    size_t offset=0;
    while(offset+4<=bytes.size()&&pages.size()<count)
    {
        size_t n=0;
        for(unsigned i=0;i<4;++i) n|=static_cast<size_t>(bytes[offset++])<<(8*i);
        if(n>bytes.size()-offset||n>16*1024*1024) return {};
        pages.emplace_back(bytes.begin()+offset,bytes.begin()+offset+n);
        offset+=n;
    }
    if(offset!=bytes.size()||pages.size()!=count) return {};
    return pages;
}
inline std::vector<std::vector<unsigned char>> RenderPreviewPages(const fs::path& path,unsigned count,
    const std::function<bool()>& cancelled)
{
    return RenderPreviewPagesWithEngine(ImageWorkerPath(util::QpdfPath()),path,count,cancelled);
}
inline unsigned PageCountWithEngine(const fs::path& engine,const fs::path& path,const std::function<bool()>& cancelled)
{
    const auto data=Capture(engine,{L"--warning-exit-0",L"--show-npages",path.wstring()},128,cancelled);
    if(data.empty()) return 0;
    unsigned n=0;
    for(auto ch:data) { if(ch>='0'&&ch<='9') { if(n>1000000) return 0; n=n*10+ch-'0'; } else if(ch!='\r'&&ch!='\n'&&ch!=' ') return 0; }
    return n;
}
inline unsigned PageCount(const fs::path& path,const std::function<bool()>& cancelled)
{ return PageCountWithEngine(util::QpdfPath(),path,cancelled); }
inline std::vector<unsigned char> RenderWithEngine(const fs::path& gs,const fs::path& path,unsigned page,const std::function<bool()>& cancelled,int dpi=96)
{
    if(!Available(gs)) return {};
    // Render at 96 DPI, preserve page proportions and crop box. Cap captured PNG size.
    return Capture(gs,{L"-q",L"-dSAFER",L"-dBATCH",L"-dNOPAUSE",L"-dPDFSTOPONERROR",L"-sstdout=%stderr",
        L"-sDEVICE=png16m",L"-dUseCropBox",L"-r"+std::to_wstring(dpi),L"-dTextAlphaBits=4",L"-dGraphicsAlphaBits=4",
        L"-dFirstPage="+std::to_wstring(page),L"-dLastPage="+std::to_wstring(page),L"-sOutputFile=%stdout",L"-f",path.wstring()},32*1024*1024,cancelled);
}
inline std::vector<unsigned char> Render(const fs::path& path,unsigned page,const std::function<bool()>& cancelled,int dpi=96)
{ return RenderWithEngine(GhostscriptPath(),path,page,cancelled,dpi); }

// Accept positive page numbers and ascending, comma-separated ranges only.
// The normalized string goes to QPDF as a single argument.
inline bool NormalizePages(std::wstring_view input, unsigned available, std::wstring& range, unsigned& count)
{
    range.clear();
    count = 0;
    if (!available) return false;
    auto spaces = [&] { while (input.starts_with(L' ')) input.remove_prefix(1); };
    const auto number = [&]() {
        spaces();
        unsigned value = 0;
        while (!input.empty() && input.front() >= L'0' && input.front() <= L'9')
        {
            const auto next = 10ULL * value + (input.front() - L'0');
            if (next > available) return 0u;
            value = static_cast<unsigned>(next);
            input.remove_prefix(1);
        }
        spaces();
        return value;
    };
    spaces();
    if (input.empty()) { range = L"1-z"; count = available; return true; }
    for (;;)
    {
        const auto first = number();
        if (!first) return false;
        auto last = first;
        if (input.starts_with(L'-'))
        {
            input.remove_prefix(1);
            last = number();
            if (last < first) return false;
        }
        if (!range.empty()) range += L',';
        range += std::to_wstring(first);
        if (last != first) range += L"-" + std::to_wstring(last);
        if (count > UINT_MAX - (last - first + 1)) return false;
        count += last - first + 1;
        if (input.empty()) return true;
        if (!input.starts_with(L',')) return false;
        input.remove_prefix(1);
    }
}

inline std::wstring AssemblePages(const fs::path& q, const std::vector<fs::path>& inputs,
    std::wstring_view pages, const fs::path& output, const std::function<bool()>& cancelled)
{
    if (!Available(q)) return L"Extract the full portable ZIP to use QPDF.";
    if (inputs.empty() || (inputs.size() > 1 && !pages.empty())) return L"Choose a single PDF to extract pages.";
    if (util::Lower(output.extension().wstring()) != L".pdf" || output.filename().native().contains(L':'))
        return L"Choose a new PDF filename.";
    if (GetFileAttributesW(output.c_str()) != INVALID_FILE_ATTRIBUTES) return L"That name is already in use. Choose a new filename.";
    Scratch scratch;
    if (scratch.folder.empty()) return L"Cannot prepare a temporary folder.";
    std::vector<std::unique_ptr<util::Handle>> locks;
    std::vector<std::wstring> args{L"--empty", L"--pages"};
    size_t length = q.native().size()+64;
    uint64_t expected = 0;
    for (const auto& path : inputs)
    {
        if (cancelled()) return L"Cancelled.";
        length += path.native().size()+12;
        if (length + pages.size() > 32000) return L"Too many paths for one operation. Combine fewer files at a time.";
        if (!path.is_absolute() || util::Lower(path.extension().wstring()) != L".pdf") return L"Select local PDF files.";
        auto lock = std::make_unique<util::Handle>(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        const auto file = path.filename().wstring();
        if (!lock->Valid() || !GetFileInformationByHandle(lock->value,&info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE)))
            return L"Cannot open this local file: " + file;
        locks.push_back(std::move(lock));
        if (util::RunQpdf(q,{L"--is-encrypted",path.wstring()},INVALID_HANDLE_VALUE,cancelled) != 2 ||
            util::RunQpdf(q,{L"--check",path.wstring()},INVALID_HANDLE_VALUE,cancelled) != 0)
            return L"Check that this PDF is valid and unencrypted: " + file;
        const auto available = PageCountWithEngine(q,path,cancelled);
        if (!available) return L"Cannot read pages in " + file;
        std::wstring range;
        unsigned count = 0;
        if (!NormalizePages(pages,available,range,count))
            return std::format(L"Use page numbers from 1 to {} and ascending ranges, such as 1-3, 5.",available);
        expected += count;
        args.push_back(path.wstring());
        args.push_back(range);
    }
    args.insert(args.end(),{L"--",L"-"});
    const auto result = util::CompressPdfAdvanced(q,inputs.front(),q,std::move(args),cancelled,scratch.folder,true);
    scratch.Track(result.partial);
    scratch.Track(result.output);
    if (cancelled()) return L"Cancelled.";
    if (result.output.empty() || !result.error.empty() || PageCountWithEngine(q,result.output,cancelled) != expected)
        return L"Could not verify the new PDF. No output was saved.";
    if (cancelled()) return L"Cancelled.";
    if (!CopyFileW(result.output.c_str(),output.c_str(),TRUE)) return util::ErrorText(GetLastError());
    return {};
}
}
