// 此函数会以源码形式在独立 Worker 中运行，不依赖页面作用域。
function edaStepMesh(result) {
    'use strict';
    const limit = 600000;
    const sequence = a => Array.isArray(a) || (ArrayBuffer.isView(a) && !(a instanceof DataView));
    if (!result?.success) throw Error('STEP 解析失败，请检查文件是否完整');
    if (!Array.isArray(result.meshes) || !result.meshes.length) throw Error('STEP 文件中没有可预览的实体');
    if (result.meshes.length > limit) throw Error('STEP 装配的子网格过多，无法预览');

    // OCCT 已将装配位置应用到顶点。合并时，每个网格的索引仍从零开始。
    let vertices = 0, triangles = 0;
    for (const mesh of result.meshes) {
        const xyz = mesh?.attributes?.position?.array, ids = mesh?.index?.array;
        if (!sequence(xyz) || !sequence(ids) || xyz.length % 3 || ids.length % 3)
            throw Error('STEP 网格坐标或三角面数据不完整');
        vertices += xyz.length / 3;
        triangles += ids.length / 3;
        if (vertices > limit) throw Error('STEP 模型超过 60 万个顶点，无法预览');
        if (triangles > limit) throw Error('STEP 模型超过 60 万个三角面，无法预览');
    }
    if (!vertices || !triangles) throw Error('STEP 文件中没有可显示的三角面');

    // OCCT 输出线性 RGB，绘制器与 OBJ 颜色一样使用 8 位 sRGB。
    function rgb(value, fallback) {
        if (!sequence(value) || value.length < 3) return fallback;
        const color = [];
        for (let j = 0; j < 3; ++j) {
            if (!Number.isFinite(value[j])) return fallback;
            const x = Math.max(0, Math.min(1, value[j]));
            color.push(Math.round(255 * (x <= 0.0031308 ? 12.92*x : 1.055*x**(1/2.4) - 0.055)));
        }
        return color;
    }

    const positions = new Float32Array(vertices*3);
    const indices = new Uint32Array(triangles*3);
    const colors = new Uint8Array(triangles*3);
    let base = 0, offset = 0, hasArea = false;
    for (const mesh of result.meshes) {
        const xyz = mesh.attributes.position.array, ids = mesh.index.array;
        const count = xyz.length / 3;
        for (let i = 0; i < xyz.length; ++i) {
            if (!Number.isFinite(xyz[i]) || !Number.isFinite(Math.fround(xyz[i])))
                throw Error('STEP 模型包含无效顶点坐标');
            positions[base*3+i] = xyz[i];
        }
        const color = rgb(mesh.color, [149,161,181]);
        for (let i = 0; i < ids.length; ++i) {
            const v = ids[i];
            if (!Number.isInteger(v) || v < 0 || v >= count) throw Error('STEP 模型顶点索引越界');
            indices[offset+i] = base+v;
            colors[offset+i] = color[i%3];
        }
        // B-Rep 的 first 和 last 均为当前子网格内的三角面编号，包含两端。
        const faces = mesh.brep_faces ?? [];
        if (!Array.isArray(faces) || faces.length > limit) throw Error('STEP 面分组数据无效');
        let next = 0;
        for (const face of faces) {
            const first = face?.first, last = face?.last;
            if (!Number.isInteger(first) || !Number.isInteger(last) || first < next ||
                last < first-1 || last >= ids.length/3)
                throw Error('STEP 面分组范围无效');
            next = last+1;
            if (!face.color) continue;
            const fill = rgb(face.color, color);
            for (let i = first; i <= last; ++i) colors.set(fill, offset+i*3);
        }
        for (let i = 0; !hasArea && i < ids.length; i += 3) {
            const a = indices[offset+i]*3, b = indices[offset+i+1]*3, c = indices[offset+i+2]*3;
            const u = positions[b]-positions[a], v = positions[b+1]-positions[a+1], w = positions[b+2]-positions[a+2];
            const x = positions[c]-positions[a], y = positions[c+1]-positions[a+1], z = positions[c+2]-positions[a+2];
            hasArea = v*z !== w*y || w*x !== u*z || u*y !== v*x;
        }
        offset += ids.length;
        base += count;
    }
    if (!hasArea) throw Error('STEP 模型所有三角面均退化，无法预览');
    return {positions, indices, colors, triangles};
}
