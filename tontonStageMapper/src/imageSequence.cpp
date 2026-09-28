#include "imageSequence.h"

void ImageSequence::setup(string path)
{
    // read the directory for the images
    // we know that they are named in seq
    ofDirectory dir;
    int nFiles = dir.listDir(path);
    dir.sort();
    if(nFiles)
    {
        for(size_t i=0; i<dir.size(); i++)
        {
            m_paths.push_back(dir.getPath(i));
        }
    }
    m_images.reserve(m_paths.size());
}

bool ImageSequence::loadNext()
{
    if (m_images.size() == m_paths.size()) return false;

    // decode + texture upload of one image
    m_images.push_back(ofImage());
    m_images.back().load(m_paths[m_images.size() - 1]);
    return true;
}

bool ImageSequence::isLoaded() const
{
    return m_images.size() == m_paths.size();
}

void ImageSequence::draw(int width, int height, uint32_t fps)
{
    if (m_images.empty()) return;

    float time = ofGetElapsedTimef();
    int modVal = (int)(time * fps);
    int imageIdx = modVal % size(m_images);
    m_images[imageIdx].draw(0, 0, width, height);
}

void ImageSequence::release()
{
    m_images.clear();  // frees the textures
    m_paths.clear();
}
