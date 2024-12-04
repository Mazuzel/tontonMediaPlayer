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
            // add the image to the vector
            string filePath = dir.getPath(i);
            m_images.push_back(ofImage());
            m_images.back().load(filePath);
        }

    }
}

void ImageSequence::draw(int width, int height)
{
    float time = ofGetElapsedTimef();
    float fps = 2;
    int modVal = (int)(time * fps);
    int imageIdx = modVal % size(m_images);
    if (size(m_images) > 0)
    {
        m_images[imageIdx].draw(0, 0, width, height);
    }
}
