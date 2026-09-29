#include "imageSequence.h"
#include "mediaBudget.h"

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

    if (m_images.size() == 1)
    {
        const ofPixels& pixels = m_images.back().getPixels();
        m_width = pixels.getWidth();
        m_height = pixels.getHeight();
        m_channels = pixels.getNumChannels();
        m_isPng = ofToLower(ofFilePath::getFileExt(m_paths[0])) == "png";
        if (m_channels == 4)
        {
            const unsigned char* data = pixels.getData();
            for (size_t i = 3; i < pixels.size() && !m_alphaUsed; i += 4) m_alphaUsed = data[i] < 255;
        }
    }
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

std::string ImageSequence::budgetIssue() const
{
    std::vector<std::string> issues;
    if (m_width > MediaBudget::kTvScreenMaxSize || m_height > MediaBudget::kTvScreenMaxSize)
    {
        issues.push_back(ofToString(m_width) + "x" + ofToString(m_height) + " > " + ofToString(MediaBudget::kTvScreenMaxSize) + "x" + ofToString(MediaBudget::kTvScreenMaxSize));
    }
    if (!m_alphaUsed && (m_isPng || m_channels == 4))
    {
        issues.push_back("no transparency used: save as JPEG (decodes ~20x faster)");
    }
    return ofJoinString(issues, ", ");
}

void ImageSequence::release()
{
    m_images.clear();  // frees the textures
    m_paths.clear();
}
