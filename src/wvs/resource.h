#pragma once
#include "ztl/ztl.h"

class ResourceManager {
public:
    static IWzPropertyPtr GetProperty(const wchar_t* sPath) {
        try {
            Ztl_variant_t vObj = get_rm()->GetObjectA(sPath);
            IUnknownPtr pUnk = vObj.GetUnknown();
            if (!pUnk) {
                LOG_ERROR("ResourceManager::GetProperty - Object not found: %ls", sPath);
                return nullptr;
            }
            
