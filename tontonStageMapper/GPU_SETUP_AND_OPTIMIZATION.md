# NVIDIA GPU Setup & OpenFrameworks Shader Optimization

## 1. GPU Driver Setup - COMPLETED ✓

**What was done:**
- Installed `nvidia-open-dkms` driver (590.48 series) matching your system
- Installed `lib32-nvidia-utils` for 32-bit OpenGL support

**Next step:**
```bash
# REBOOT YOUR SYSTEM
sudo reboot
```

After reboot, verify GPU is working:
```bash
glxinfo | grep "OpenGL version"  # Should show NVIDIA GLX info
glxinfo | grep "nvidia"           # Should list NVIDIA in features
```

---

## 2. OpenFrameworks Configuration for GPU

### Update ofApp.h with GPU-friendly settings:

```cpp
// In ofApp.h, add these settings:
void setupGpuOptimizations() {
    // Request high-performance GPU context
    ofSetVerticalSync(true);
    
    // Disable CPU-side sync delays
    glFinish();  // Flush all GPU commands
}
```

### Key settings in setup():

```cpp
// ALREADY GOOD in your code:
ofSetVerticalSync(true);      // ✓ Reduces CPU spinning
ofSetFrameRate(m_videoRefreshRate);

// ADD THESE for better GPU utilization:
glEnable(GL_FRAMEBUFFER_SRGB);  // Enable sRGB framebuffer (better colors)
```

---

## 3. Shader Optimization Tips

### In your `drawInScreen()` function:

**Current issue:** You're creating/setting uniforms every frame. Optimize by:

```cpp
// BEFORE shader.begin(), set uniforms ONCE per session change:
m_defaultShader.begin();
    m_defaultShader.setUniform1f("time", ofGetElapsedTimef());
    m_defaultShader.setUniform1f("bpm", 60.0);
    m_defaultShader.setUniform2f("resolution", fbo.getWidth(), fbo.getHeight());
    m_defaultShader.setUniform1i("screenId", screenId);
    // Draw happens here
ofDrawRectangle(0, 0, fbo.getWidth(), fbo.getHeight());
m_defaultShader.end();
```

**Optimization:** Cache resolution and screen ID:
```cpp
// In ofApp.h:
struct ShaderUniforms {
    GLuint timeLoc, bpmLoc, resLoc, screenLoc;
};
ShaderUniforms m_defaultShaderUniforms;

// In setup():
m_defaultShaderUniforms.timeLoc = glGetUniformLocation(m_defaultShader.getProgram(), "time");
m_defaultShaderUniforms.bpmLoc = glGetUniformLocation(m_defaultShader.getProgram(), "bpm");
// ... etc

// Then use glUniform* directly (faster):
glUniform1f(m_defaultShaderUniforms.timeLoc, ofGetElapsedTimef());
```

---

## 4. FBO Optimization

Your current FBO allocation:
```cpp
pfbo.at(0).allocate(width, height, GL_RGBA);  // Good
pfbo.at(1).allocate(width, height, GL_RGBA);  // Good
```

**Add:** Use GL_UNSIGNED_BYTE format for better performance on older GPUs:
```cpp
pfbo.at(0).allocate(width, height, GL_RGBA, GL_UNSIGNED_BYTE);
```

---

## 5. Monitor GPU Usage After Reboot

```bash
# Install GPU monitor (optional):
sudo pacman -S gpustat
gpustat -i 1  # Watch GPU usage in real-time

# Or use nvidia-settings:
nvidia-settings
```

---

## 6. Disable CPU Fallback

Edit `/etc/X11/xorg.conf.d/` (if exists) or create a test:

In your app, verify GPU is being used:
```cpp
// Add to ofApp::setup():
ofLog() << "OpenGL Renderer: " << glGetString(GL_RENDERER);  // Should show "NVIDIA GeForce 610M"
ofLog() << "OpenGL Version: " << glGetString(GL_VERSION);
```

---

## 7. Common Issues & Fixes

| Issue | Solution |
|-------|----------|
| Still using Mesa after reboot | Check `glxinfo` output, may need to update xorg config |
| Shaders still slow | Profile with `gprof` or check shader compilation warnings |
| Black screen/crashes | Your GPU is very old; may need to reduce resolution or shader complexity |

---

## 8. What To Do Now

1. **Reboot immediately**
2. Run verification commands above
3. Restart your app
4. If shaders are NOW fast → GPU driver issue was the problem ✓
5. If still slow → Apply shader optimizations above

---

## GeForce 610M Specific Notes

Your GPU is from 2012 and has:
- 1GB VRAM
- Kepler architecture (supports OpenGL 4.1+)
- **Can handle shaders efficiently, but not complex ones**

**Recommended shader optimizations for 610M:**
- Keep pixel shaders simple (avoid nested loops)
- Use `mediump` precision hints
- Avoid heavy texture sampling in loops
- Pre-compute expensive calculations in vertex shaders

Check your shader files in `bin/data/shaders/` - if they have nested loops or many texture lookups, they'll be slow on 610M even with driver.
