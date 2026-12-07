#include "user_file_write_backend.hpp"
#include "user_file_write_operation.hpp"
namespace helengine::windows {
::IUserFileWriteOperation* WindowsUserFileWriteBackend::BeginPublish(HeCppString path,Array<uint8_t>* payload,HeCppString sha256,int64_t length,int32_t maximumBytes) {
    if(!payload||payload->Length<0) return new WindowsUserFileWriteOperation(Worker->RejectWrite(UserFileNativeError::InvalidPayload,"Payload is required."));
    if(payload->Length>UserFileWorker::MaximumImmutableBytes||payload->Length>maximumBytes) return new WindowsUserFileWriteOperation(Worker->RejectWrite(UserFileNativeError::TooLarge,"Payload exceeds its byte bound."));
    std::vector<uint8_t> bytes;if(payload->Length) bytes.assign(payload->Data,payload->Data+payload->Length);
    return new WindowsUserFileWriteOperation(Worker->BeginPublish(path.raw(),bytes,sha256.raw(),length,maximumBytes));
}
::IUserFileWriteOperation* WindowsUserFileWriteBackend::BeginReplace(HeCppString path,Array<uint8_t>* descriptor,HeCppString revision,Array<::UserFilePrecondition*>* preconditions,int32_t maximumBytes) {
    if(!descriptor||descriptor->Length<0||!preconditions||preconditions->Length<0) return new WindowsUserFileWriteOperation(Worker->RejectWrite(UserFileNativeError::InvalidPayload,"Descriptor and preconditions are required."));
    if(descriptor->Length>UserFileWorker::MaximumDescriptorBytes||descriptor->Length>maximumBytes) return new WindowsUserFileWriteOperation(Worker->RejectWrite(UserFileNativeError::TooLarge,"Descriptor exceeds its byte bound."));
    if(preconditions->Length>UserFileWorker::MaximumPreconditions) return new WindowsUserFileWriteOperation(Worker->RejectWrite(UserFileNativeError::InvalidLimit,"Too many preconditions."));
    std::vector<UserFileWorker::Precondition> conditions;conditions.reserve(static_cast<size_t>(preconditions->Length));
    for(int32_t i=0;i<preconditions->Length;++i) {
        auto* entry=(*preconditions)[i];if(!entry) return new WindowsUserFileWriteOperation(Worker->RejectWrite(UserFileNativeError::InvalidPayload,"A precondition is null."));
        conditions.push_back({entry->get_RelativePath().raw(),entry->get_Sha256().raw(),entry->get_Length()});
    }
    std::vector<uint8_t> bytes;if(descriptor->Length) bytes.assign(descriptor->Data,descriptor->Data+descriptor->Length);
    return new WindowsUserFileWriteOperation(Worker->BeginReplace(path.raw(),bytes,revision.raw(),conditions,maximumBytes));
}
}
