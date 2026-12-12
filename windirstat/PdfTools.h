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
inline bool Available(const fs::path& p)
{
    const auto a=GetFileAttributesW(p.c_str()); return a!=INVALID_FILE_ATTRIBUTES && !(a&FILE_ATTRIBUTE_DIRECTORY);
}
struct Settings
{
    int mode=1, dpi=250, quality=90, mono=600, color=0, encoding=0;
    bool flattenLayers=false, flattenAnnotations=false;
};
inline std::vector<std::wstring> Arguments(const fs::path& path, const Settings& s)
{
    if(s.mode==0)
    {
        std::vector<std::wstring> a{L"--object-streams=generate",L"--recompress-flate",L"--compression-level=9"};
        if(s.flattenAnnotations) a.push_back(L"--flatten-annotations=all");
        a.push_back(path.wstring()); a.push_back(L"-"); return a;
    }
    std::vector<std::wstring> a{L"-q",L"-dSAFER",L"-dBATCH",L"-dNOPAUSE",L"-dPDFSTOPONERROR",L"-sstdout=%stderr",L"-sOutputFile=%stdout"};
    if(s.mode==2)
    {
        a.push_back(s.color==2?L"-sDEVICE=pdfimage8":L"-sDEVICE=pdfimage24");
        a.push_back(L"-r"+std::to_wstring(s.dpi));
        a.push_back(s.encoding==1?L"-sCompression=Flate":L"-sCompression=jpeg");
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
inline util::PdfResult CompressWithEngines(const fs::path& q,const fs::path& gs,const fs::path& input,const Settings& s,const std::function<bool()>& cancelled)
{
    if(s.mode!=0&&!Available(gs)) { util::PdfResult r; r.error=L"Ghostscript is missing. Extract the complete portable package."; return r; }
    return util::CompressPdfAdvanced(q,input,s.mode==0?q:gs,Arguments(input,s),cancelled);
}
inline util::PdfResult Compress(const fs::path& input,const Settings& s,const std::function<bool()>& cancelled)
{ return CompressWithEngines(util::QpdfPath(),GhostscriptPath(),input,s,cancelled); }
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
inline unsigned PageCountWithEngine(const fs::path& engine,const fs::path& path,const std::function<bool()>& cancelled)
{
    const auto data=Capture(engine,{L"--show-npages",path.wstring()},128,cancelled);
    if(data.empty()) return 0;
    unsigned n=0;
    for(auto ch:data) { if(ch>='0'&&ch<='9') { if(n>1000000) return 0; n=n*10+ch-'0'; } else if(ch!='\r'&&ch!='\n'&&ch!=' ') return 0; }
    return n;
}
inline unsigned PageCount(const fs::path& path,const std::function<bool()>& cancelled)
{ return PageCountWithEngine(util::QpdfPath(),path,cancelled); }
inline std::vector<unsigned char> RenderWithEngine(const fs::path& gs,const fs::path& path,unsigned page,const std::function<bool()>& cancelled)
{
    if(!Available(gs)) return {};
    // Render at 96 DPI, preserve page proportions and crop box. Cap captured PNG size.
    return Capture(gs,{L"-q",L"-dSAFER",L"-dBATCH",L"-dNOPAUSE",L"-dPDFSTOPONERROR",L"-sstdout=%stderr",
        L"-sDEVICE=png16m",L"-dUseCropBox",L"-r96",L"-dTextAlphaBits=4",L"-dGraphicsAlphaBits=4",
        L"-dFirstPage="+std::to_wstring(page),L"-dLastPage="+std::to_wstring(page),L"-sOutputFile=%stdout",L"-f",path.wstring()},32*1024*1024,cancelled);
}
inline std::vector<unsigned char> Render(const fs::path& path,unsigned page,const std::function<bool()>& cancelled)
{ return RenderWithEngine(GhostscriptPath(),path,page,cancelled); }
}
