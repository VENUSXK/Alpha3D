// renderer/Texture.cpp
#pragma once

#include "renderer/Texture.h"

#include <cstdio>
#include <assimp/texture.h>

#include "stb_image.h"


Texture::Texture(aiString tex_name, const std::string& directory, const std::string& typeName, const aiTexture* embedded) {
    const bool loaded = embedded ? LoadEmbedded(mId, *embedded)
        : Load2D(mId, directory + '/' + tex_name.C_Str());
    if (!loaded) {
        mId = typeName == "normal" ? DefaultTextures::Normal() : DefaultTextures::White();
        LOG_ERROR("Failed to load model texture '{}'", tex_name.C_Str());
    }
    this->mType = typeName;
    this->mName = tex_name.C_Str();
}

bool Texture::LoadEmbedded(unsigned int& texture, const aiTexture& embedded) {
    int width = static_cast<int>(embedded.mWidth);
    int height = static_cast<int>(embedded.mHeight);
    int channels = 0;
    unsigned char* decoded = nullptr;
    const void* pixels = embedded.pcData;
    GLenum format = GL_BGRA;
    if (embedded.mHeight == 0) {
        stbi_set_flip_vertically_on_load(false);
        decoded = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(embedded.pcData),
            static_cast<int>(embedded.mWidth), &width, &height, &channels, STBI_rgb_alpha);
        if (!decoded) return false;
        pixels = decoded;
        format = GL_RGBA;
    }
    if (!texture) glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    // Color maps are converted from sRGB by the PBR shaders; data maps stay linear.
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, format, GL_UNSIGNED_BYTE, pixels);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glBindTexture(GL_TEXTURE_2D, 0);
    stbi_image_free(decoded);
    return true;
}

Texture::Texture(const std::string& path) {

    glGenTextures(1, &mId);
    glBindTexture(GL_TEXTURE_2D, mId);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    int nrChannels;
    unsigned char* data = stbi_load(path.c_str(), &width, &height, &nrChannels, 0);
    if (data) {
        GLenum format = (nrChannels == 4) ? GL_RGBA : GL_RGB;
        glTexImage2D(GL_TEXTURE_2D, 0, format, width, height, 0, format, GL_UNSIGNED_BYTE, data);
        glGenerateMipmap(GL_TEXTURE_2D);
        LOG_INFO("Texture loaded: {}", path);
    }
    else {
        LOG_ERROR("Failed to load texture: {}", path);
    }
    stbi_image_free(data);
}

Texture::~Texture() {
    //glDeleteTextures(1, &mId);
}

void Texture::Bind(unsigned int slot) {
    glActiveTexture(GL_TEXTURE0 + slot);
    glBindTexture(GL_TEXTURE_2D, mId);
}

bool Texture::Load2D(unsigned int& texture, const std::string& path, unsigned int internalFormat) {
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char* data = stbi_load(path.c_str(), &width, &height, &channels, STBI_rgb_alpha);
    if (!data) {
        LOG_ERROR("Failed to load texture: {}", path);
        return false;
    }

    if (!texture) glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glBindTexture(GL_TEXTURE_2D, 0);
    stbi_image_free(data);
    return true;
}

bool Texture::Load3D(unsigned int& texture, unsigned int size, const std::string& pathTemplate) {
    if (!texture) glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_3D, texture);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, size, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    for (unsigned int layer = 0; layer < size; ++layer) {
        char path[512] = {};
        std::snprintf(path, sizeof(path), pathTemplate.c_str(), layer);

        int width = 0;
        int height = 0;
        int channels = 0;
        unsigned char* data = stbi_load(path, &width, &height, &channels, STBI_rgb_alpha);
        if (!data || width != static_cast<int>(size) || height != static_cast<int>(size)) {
            LOG_ERROR("Failed to load 3D texture layer: {}", path);
            stbi_image_free(data);
            glBindTexture(GL_TEXTURE_3D, 0);
            glDeleteTextures(1, &texture);
            texture = 0;
            return false;
        }

        glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, layer, size, size, 1, GL_RGBA, GL_UNSIGNED_BYTE, data);
        stbi_image_free(data);
    }

    glGenerateMipmap(GL_TEXTURE_3D);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_REPEAT);
    glBindTexture(GL_TEXTURE_3D, 0);
    return true;
}
