#pragma once

#include "ofMain.h"
#include "Vec2.h"
#include "Vec3.h"

// Number of subdivisions along each edge of the quad.
// Higher values give smoother texture mapping on deformed quads.
#define QUAD_SUBDIVISIONS 16

class QuadSurface {
	public:
		QuadSurface();
		~QuadSurface();

		void setup();
		void setup(
			Vec3 p1, Vec3 p2, Vec3 p3, Vec3 p4,
			Vec2 t1, Vec2 t2, Vec2 t3, Vec2 t4);
		void draw(ofTexture& texture, bool overrideTexCoords=false);
		void setVertices(std::vector<Vec3> v);
		void setTexCoords(std::vector<Vec2> t);

		Vec2 getTexCoord(int index);
		std::vector<Vec3> getVertices();
		std::vector<Vec2> getTexCoords();
	
		void setPerspectiveWarping(bool b);
		bool getPerspectiveWarping();
	
		ofRectangle getMeshBoundingBox();

	private:
		/// Rebuild the subdivided mesh from corner data.
		void rebuildMesh();

		Vec3 _corners[4];      ///< Corner vertices: TL, TR, BR, BL
		Vec2 _texCorners[4];   ///< Corner tex coords matching _corners order

		bool _perspectiveWarping;
		ofMesh mesh;            ///< Subdivided mesh with custom tex coords
		ofMesh _meshOverride;   ///< Subdivided mesh with normalized (0-1) tex coords
};
