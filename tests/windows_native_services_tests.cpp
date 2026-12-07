#include "user_file_worker.hpp"
#include "image_decode_worker.hpp"
#include "windows_file_handle.hpp"
#include "windows_sha256.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace helengine::windows;
namespace {
/// Fails the focused executable immediately with a useful diagnostic.
void Require(bool condition,const std::string& message){if(!condition)throw std::runtime_error(message);}
/// Waits only in this test harness; production operation polling never waits.
void Await(const std::shared_ptr<UserFileRequest>& request){const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);while(!request->IsReady()){Require(std::chrono::steady_clock::now()<deadline,"File request timed out.");std::this_thread::sleep_for(std::chrono::milliseconds(1));}}
/// Waits for a native image result under a fixed test deadline.
void Await(const std::shared_ptr<ImageDecodeRequest>& request){const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);while(!request->IsReady()){Require(std::chrono::steady_clock::now()<deadline,"Image request timed out.");std::this_thread::sleep_for(std::chrono::milliseconds(1));}}
/// Builds the same canonical payload identity used by publication.
std::string Digest(const std::vector<uint8_t>& bytes){WindowsSha256 hash;hash.Add(bytes.data(),bytes.size());return hash.Finish();}
/// Loads synthetic fixtures only; the test root is supplied explicitly by the caller.
std::vector<uint8_t> Load(const std::filesystem::path& path){std::ifstream file(path,std::ios::binary);Require(bool(file),"Missing fixture: "+path.string());return std::vector<uint8_t>(std::istreambuf_iterator<char>(file),{});}
/// Converts short literal payloads into immutable byte vectors.
std::vector<uint8_t> Bytes(const char* value){return std::vector<uint8_t>(value,value+std::char_traits<char>::length(value));}
/// Polls and checks one operation's exact portable error category.
void Expect(const std::shared_ptr<UserFileRequest>& request,UserFileNativeError error){Await(request);Require(request->Result().Error==error,"Unexpected file result (expected "+std::to_string(static_cast<int>(error))+"): "+request->Result().Message+" category="+std::to_string(static_cast<int>(request->Result().Error)));}
/// Runs one process against a common starting revision; exactly one cooperating publisher can succeed.
int CasChild(const std::string& root,const std::string& revision,const char* contents){UserFileWorker worker(root);auto request=worker.BeginReplace("descriptor.json",Bytes(contents),revision,{},65536);Await(request);return request->Result().Committed?0:request->Result().Error==UserFileNativeError::Conflict?3:4;}
/// Starts a hidden native child process without invoking a shell or inheriting terminal handles.
PROCESS_INFORMATION StartChild(const std::string& root,const std::string& revision,const char* contents){char executable[32768]{};Require(GetModuleFileNameA(nullptr,executable,sizeof(executable))!=0,"Cannot locate test executable.");std::string command="\""+std::string(executable)+"\" --cas-child \""+root+"\" "+revision+" "+contents;STARTUPINFOA startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION process{};Require(CreateProcessA(executable,command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&process)!=FALSE,"Cannot start cooperative CAS child.");return process;}
/// Checks confinement, exact bounds, publication, reference identity, cancellation and interprocess CAS.
void Files(const std::string& root){
    const auto asset=Bytes("asset-original"),original=Bytes("descriptor-original"),replacement=Bytes("descriptor-replacement");const auto assetHash=Digest(asset),originalHash=Digest(original);
    UserFileWorker worker(root);
    Expect(worker.BeginList("",0),UserFileNativeError::InvalidLimit);
    for(const char* path:{"../outside.txt","/absolute","a/../b","a\\b","a:b","a//b","a/.","CON","file.","bad\x01"})Expect(worker.BeginRead(path,100),UserFileNativeError::InvalidPath);
    Expect(worker.BeginRead("junction/outside.txt",100),UserFileNativeError::SymbolicLink);
    {UserFileWorker escaped(root+"/junction");Expect(escaped.BeginRead("outside.txt",100),UserFileNativeError::SymbolicLink);}
    Expect(worker.BeginPublish("asset.bin",asset,assetHash,asset.size(),1024),UserFileNativeError::None);
    Expect(worker.BeginPublish("asset.bin",asset,assetHash,asset.size(),1024),UserFileNativeError::None);
    const auto other=Bytes("different");Expect(worker.BeginPublish("asset.bin",other,Digest(other),other.size(),1024),UserFileNativeError::Conflict);
    Expect(worker.BeginPublish("bad.bin",asset,std::string(64,'0'),asset.size(),1024),UserFileNativeError::InvalidPayload);
    auto read=worker.BeginRead("asset.bin",static_cast<int>(asset.size()));Expect(read,UserFileNativeError::None);Require(read->Result().Bytes==asset,"Read did not preserve exact bytes.");
    Expect(worker.BeginRead("asset.bin",static_cast<int>(asset.size())-1),UserFileNativeError::TooLarge);
    Expect(worker.BeginPublish("descriptor.json",original,originalHash,original.size(),65536),UserFileNativeError::None);
    Expect(worker.BeginReplace("descriptor.json",replacement,originalHash,{{"asset.bin",std::string(64,'0'),static_cast<int64_t>(asset.size())}},65536),UserFileNativeError::Conflict);
    auto replace=worker.BeginReplace("descriptor.json",replacement,originalHash,{{"asset.bin",assetHash,static_cast<int64_t>(asset.size())}},65536);Expect(replace,UserFileNativeError::None);Require(replace->Result().Committed&&replace->Result().Revision==Digest(replacement),"Replace lost commit identity.");
    Expect(worker.BeginReplace("descriptor.json",original,originalHash,{},65536),UserFileNativeError::Conflict);
    auto canceled=worker.BeginPublish("cancel.bin",std::vector<uint8_t>(1024*1024,42),Digest(std::vector<uint8_t>(1024*1024,42)),1024*1024,1024*1024);canceled->Cancel();Await(canceled);Require(!canceled->Result().Committed&&canceled->Result().Error==UserFileNativeError::Canceled,"Cancellation did not prevent staged commit.");
    // Drop retained operations before exercising the fixed eight-request quota.
    read.reset();replace.reset();canceled.reset();
    std::vector<std::shared_ptr<UserFileRequest>> held;for(int i=0;i<8;++i){held.push_back(worker.BeginRead("asset.bin",1024));Expect(held.back(),UserFileNativeError::None);}Expect(worker.BeginRead("asset.bin",1024),UserFileNativeError::Busy);held.clear();
    Expect(worker.BeginList("",1),UserFileNativeError::TooManyEntries);
    auto first=StartChild(root,Digest(replacement),"process-a"),second=StartChild(root,Digest(replacement),"process-b");WindowsFileHandle firstProcess(first.hProcess),firstThread(first.hThread),secondProcess(second.hProcess),secondThread(second.hThread);
    Require(WaitForSingleObject(first.hProcess,10000)==WAIT_OBJECT_0&&WaitForSingleObject(second.hProcess,10000)==WAIT_OBJECT_0,"CAS children timed out.");DWORD firstCode=9,secondCode=9;GetExitCodeProcess(first.hProcess,&firstCode);GetExitCodeProcess(second.hProcess,&secondCode);Require((firstCode==0&&secondCode==3)||(firstCode==3&&secondCode==0),"Cross-process CAS must produce exactly one commit and one conflict: "+std::to_string(firstCode)+", "+std::to_string(secondCode));
    auto listing=worker.BeginList("",1024);Expect(listing,UserFileNativeError::None);for(const auto& entry:listing->Result().Entries)Require(entry.Name.rfind(".helengine-write-",0)!=0,"Publication leaked a staging file.");
}
/// Checks the eight EXIF transforms against top-left quadrant colors in synthetic JPEG data.
void Images(const std::filesystem::path& fixtures){
    ImageDecodeWorker worker;
    const auto png=Load(fixtures/"pixels.png");auto request=worker.Begin(png.data(),png.size(),4096,100);Await(request);auto result=request->TakeResult();Require(result.Error.empty()&&result.Width==2&&result.Height==3,"PNG decode failed: "+result.Error);Require(result.Pixels[0]==255&&result.Pixels[1]==0&&result.Pixels[2]==0&&result.Pixels[3]==255,"PNG row ordering or channel layout wrong.");Require(result.Pixels[16]==255&&result.Pixels[18]==255&&result.Pixels[19]==128,"PNG straight alpha was not preserved.");Require(result.Pixels[20]==0&&result.Pixels[21]==0&&result.Pixels[22]==0&&result.Pixels[23]==0,"Transparent PNG pixel is not canonical zero.");
    const int expected[]={0,1,3,2,0,2,3,1};const uint8_t colors[][3]={{255,0,0},{0,255,0},{0,0,255},{255,255,0}};
    for(int orientation=1;orientation<=8;++orientation){auto encoded=Load(fixtures/("orientation"+std::to_string(orientation)+".jpg"));auto decoded=worker.Begin(encoded.data(),encoded.size(),4096,1024);Await(decoded);auto image=decoded->TakeResult();Require(image.Error.empty(),"JPEG decode failed: "+image.Error);Require(image.Width==(orientation>=5?8:12)&&image.Height==(orientation>=5?12:8),"EXIF dimensions wrong for "+std::to_string(orientation));for(int channel=0;channel<3;++channel)Require(std::abs(int(image.Pixels[channel])-colors[expected[orientation-1]][channel])<20,"EXIF top-left transform wrong for "+std::to_string(orientation));}
    for(const char* name:{"profile-pixels.png","profile-orientation1.jpg"}){auto encoded=Load(fixtures/name);auto decoded=worker.Begin(encoded.data(),encoded.size(),4096,1024);Await(decoded);auto image=decoded->TakeResult();Require(image.Error.empty(),"ICC profile conversion failed: "+image.Error);}
    {auto encoded=Load(fixtures/"orientation.png");auto decoded=worker.Begin(encoded.data(),encoded.size(),4096,100);Await(decoded);auto image=decoded->TakeResult();Require(image.Error.empty()&&image.Width==3&&image.Height==2,"PNG EXIF orientation was not applied: "+image.Error);}
    auto bounded=worker.Begin(png.data(),png.size(),1,1);Await(bounded);auto small=bounded->TakeResult();Require(small.Error.empty()&&small.Width==1&&small.Height==1,"Thumbnail bounds failed.");
    auto truncated=png;truncated.pop_back();auto invalid=worker.Begin(truncated.data(),truncated.size(),10,100);Await(invalid);Require(!invalid->TakeResult().Error.empty(),"Truncated PNG accepted.");
    auto canceled=worker.Begin(png.data(),png.size(),10,100);canceled->Cancel();Await(canceled);Require(canceled->IsCanceled()&&canceled->TakeResult().Pixels.empty(),"Canceled image exposed pixels.");
    std::vector<std::shared_ptr<ImageDecodeRequest>> held;request.reset();bounded.reset();invalid.reset();canceled.reset();for(int i=0;i<8;++i){held.push_back(worker.Begin(png.data(),png.size(),10,100));Await(held.back());}auto busy=worker.Begin(png.data(),png.size(),10,100);Await(busy);Require(!busy->TakeResult().Error.empty(),"Image retained-result quota failed.");
}
}
/// Runs focused no-window tests only against the caller's explicit disposable fixture root.
int main(int argc,char** argv){try{if(argc==5&&std::string(argv[1])=="--cas-child")return CasChild(argv[2],argv[3],argv[4]);Require(argc==3,"Usage: services-tests <explicit-files-root> <synthetic-image-fixtures>");Files(argv[1]);Images(argv[2]);std::cout<<"Windows native services: file confinement, publish/CAS, cross-process lock, quotas, cancel, PNG and EXIF 1-8 passed.\n";return 0;}catch(const std::exception& error){std::cerr<<error.what()<<"\n";return 1;}}
