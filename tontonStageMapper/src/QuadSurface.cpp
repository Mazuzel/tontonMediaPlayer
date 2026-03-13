#include "QuadSurface.h"

#include <stdexcept>


QuadSurface::QuadSurface(){
	_perspectiveWarping = true;
	setup();
}

QuadSurface::~QuadSurface(){
	std::cout << "QuadSurface destructor." << std::endl;
}

void QuadSurface::setup(){
	// Create 4 corner points: TL, TR, BR, BL
	Vec3 p1 = Vec3(100, 100, 0.0f);
	Vec3 p2 = Vec3(1720, 100, 0.0f);
	Vec3 p3 = Vec3(1720, 880, 0.0f);
	Vec3 p4 = Vec3(100, 880, 0.0f);

	// Create 4 texture coordinates matching the corners
	Vec2 t1 = Vec2(0.0f, 0.0f);
	Vec2 t2 = Vec2(1.0f, 0.0f);
	Vec2 t3 = Vec2(1.0f, 1.0f);
	Vec2 t4 = Vec2(0.0f, 1.0f);

	setup(p1, p2, p3, p4, t1, t2, t3, t4);
}

void QuadSurface::setup(Vec3 p1, Vec3 p2, Vec3 p3, Vec3 p4,
						Vec2 t1, Vec2 t2, Vec2 t3, Vec2 t4)
{
	// Store corner data: [0]=TL, [1]=TR, [2]=BR, [3]=BL
	_corners[0] = p1;
	_corners[1] = p2;
	_corners[2] = p3;
	_corners[3] = p4;

	_texCorners[0] = t1;
	_texCorners[1] = t2;
	_texCorners[2] = t3;
	_texCorners[3] = t4;

	rebuildMesh();
}

// ---------------------------------------------------------------------------
// Rebuild the subdivided mesh from the 4 corner vertices and tex coords.
// Instead of 2 triangles (which produce the diagonal seam artifact on
// deformed quads), we create an NxN grid of sub-quads whose positions
// and texture coordinates are bilinearly interpolated from the corners.
// ---------------------------------------------------------------------------
void QuadSurface::rebuildMesh(){
	mesh.clear();
	_meshOverride.clear();

	const int N = QUAD_SUBDIVISIONS;
	const int res = N + 1; // number of vertices along each edge

	for(int j = 0; j <= N; ++j){
		float v = static_cast<float>(j) / N;
		for(int i = 0; i <= N; ++i){
			float u = static_cast<float>(i) / N;

			float w00 = (1.0f - u) * (1.0f - v);
			float w10 = u * (1.0f - v);
			float w11 = u * v;
			float w01 = (1.0f - u) * v;

			// Bilinear interpolation of vertex positions
			glm::vec3 pos(
				w00 * _corners[0].x + w10 * _corners[1].x + w11 * _corners[2].x + w01 * _corners[3].x,
				w00 * _corners[0].y + w10 * _corners[1].y + w11 * _corners[2].y + w01 * _corners[3].y,
				0.0f);
			mesh.addVertex(pos);
			_meshOverride.addVertex(pos);

			// Bilinear interpolation of custom texture coordinates
			glm::vec2 tc(
				w00 * _texCorners[0].x + w10 * _texCorners[1].x + w11 * _texCorners[2].x + w01 * _texCorners[3].x,
				w00 * _texCorners[0].y + w10 * _texCorners[1].y + w11 * _texCorners[2].y + w01 * _texCorners[3].y);
			mesh.addTexCoord(tc);

			// Override tex coords are simply (u, v) → full 0-1 range
			_meshOverride.addTexCoord(glm::vec2(u, v));
		}
	}

	// Generate triangle indices for the grid
	for(int j = 0; j < N; ++j){
		for(int i = 0; i < N; ++i){
			int idx = j * res + i;
			// First triangle of the sub-quad
			mesh.addTriangle(idx, idx + 1, idx + res + 1);
			_meshOverride.addTriangle(idx, idx + 1, idx + res + 1);
			// Second triangle of the sub-quad
			mesh.addTriangle(idx, idx + res + 1, idx + res);
			_meshOverride.addTriangle(idx, idx + res + 1, idx + res);
		}
	}
}

void QuadSurface::draw(ofTexture& texture, bool overrideTexCoords){
	if(!texture.isAllocated()){
		return;
	}

	bool normalizedTexCoords = ofGetUsingNormalizedTexCoords();
	ofEnableNormalizedTexCoords();

	texture.bind();
	if(overrideTexCoords){
		_meshOverride.draw();
	}else{
		mesh.draw();
	}
	texture.unbind();

	if(!normalizedTexCoords){
		ofDisableNormalizedTexCoords();
	}
}

void QuadSurface::setVertices(std::vector<Vec3> v){
	if(v.size() != 4){
		throw std::runtime_error("Wrong number of vertices");
	}
	for(int i = 0; i < 4; ++i){
		_corners[i] = v[i];
	}
	rebuildMesh();
}

void QuadSurface::setTexCoords(std::vector<Vec2> t){
	if(t.size() != 4){
		throw std::runtime_error("Wrong number of vertices");
	}
	for(int i = 0; i < 4; ++i){
		_texCorners[i] = t[i];
	}
	rebuildMesh();
}

Vec2 QuadSurface::getTexCoord(int index){
	if(index > 3){
		throw std::runtime_error("Texture coordinate index out of bounds.");
	}
	return _texCorners[index];
}

std::vector<Vec3> QuadSurface::getVertices(){
	std::vector<Vec3> v;
	v.reserve(4);
	for(int i = 0; i < 4; ++i){
		v.push_back(_corners[i]);
	}
	return v;
}

std::vector<Vec2> QuadSurface::getTexCoords(){
	std::vector<Vec2> t;
	t.reserve(4);
	for(int i = 0; i < 4; ++i){
		t.push_back(_texCorners[i]);
	}
	return t;
}

void QuadSurface::setPerspectiveWarping(bool b){
	_perspectiveWarping = b;
}

bool QuadSurface::getPerspectiveWarping(){
	return _perspectiveWarping;
}

ofRectangle QuadSurface::getMeshBoundingBox(){
	float minX = 10000.0f;
	float minY = 10000.0f;
	float maxX = 0.0f;
	float maxY = 0.0f;

	for(int i = 0; i < 4; ++i){
		if(_corners[i].x < minX) minX = _corners[i].x;
		if(_corners[i].y < minY) minY = _corners[i].y;
		if(_corners[i].x > maxX) maxX = _corners[i].x;
		if(_corners[i].y > maxY) maxY = _corners[i].y;
	}

	return ofRectangle(ofPoint(minX, minY), ofPoint(maxX, maxY));
}
