#pragma once
#include "ztl/ztl.h"

class ResourceManager {
public:
    static IWzPropertyPtr GetProperty(const wchar_t* sPath) {
        try {
            LOG_INFO("ResourceManager::GetProperty - Trying to get: %ls", sPath);
            Ztl_variant_t vObj = get_rm()->GetObjectA(sPath);
            IUnknownPtr pUnk = vObj.GetUnknown();
            if (!pUnk) {
                LOG_ERROR("ResourceManager::GetProperty - Object not found: %ls", sPath);
                return nullptr;
            }
            
