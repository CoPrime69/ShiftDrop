// The Linux side of platform/CompoundFile.h: libgsf, from the distribution.
#include "platform/CompoundFile.h"
#include "Utf.h"

#include <gsf/gsf-infile-msole.h>
#include <gsf/gsf-input-memory.h>

#include <memory>

namespace sd::platform
{
    namespace
    {
        struct Unref
        {
            void operator()(void* object) const { g_object_unref(object); }
        };
        template <class T>
        using Object = std::unique_ptr<T, Unref>;
    }

    CompoundRead ReadCompoundStream(const std::string& file, std::initializer_list<const wchar_t*> names, std::string& out)
    {
        if (file.empty())
            return CompoundRead::NotCompound;
        // Over `file` itself, which outlives it.
        const Object<GsfInput> memory(gsf_input_memory_new(reinterpret_cast<const guint8*>(file.data()), static_cast<gsf_off_t>(file.size()), FALSE));
        if (!memory)
            return CompoundRead::OutOfMemory;
        const Object<GsfInfile> storage(gsf_infile_msole_new(memory.get(), nullptr));
        if (!storage)
            return CompoundRead::NotCompound;
        Object<GsfInput> stream;
        for (const wchar_t* name : names)
        {
            stream.reset(gsf_infile_child_by_name(storage.get(), Narrow(name).c_str()));
            // A folder with that name is not a stream (-1 children is what a stream has).
            if (stream && GSF_IS_INFILE(stream.get()) && gsf_infile_num_children(GSF_INFILE(stream.get())) >= 0)
                stream.reset();
            if (stream)
                break;
        }
        if (!stream)
            return CompoundRead::NoStream;
        const gsf_off_t size = gsf_input_size(stream.get());
        if (size > (gsf_off_t{ 1 } << 31))
            return CompoundRead::TooLarge;
        // A stream is part of the file: one that says it is longer is damaged, and gets no memory.
        if (size < 0 || static_cast<size_t>(size) > file.size())
            return CompoundRead::Unreadable;
        std::string data(static_cast<size_t>(size), '\0');
        if (!data.empty() && !gsf_input_read(stream.get(), data.size(), reinterpret_cast<guint8*>(data.data())))
            return CompoundRead::Unreadable;
        out = std::move(data);
        return CompoundRead::Ok;
    }

    bool CanReadCompoundFiles(std::wstring*)
    {
        return true;
    }
}
