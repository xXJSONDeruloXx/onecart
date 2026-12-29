// The single-view handheld path streams prelit car vertices. Each atlas is
// submitted once per vehicle instead of separately for every moving part.
struct HandheldCars {
    b3gfx::BufferId vb = b3gfx::kNone, ib = b3gfx::kNone;
    std::vector<b3gfx::Vertex> vertices;
    std::vector<std::uint32_t> indices, remap;
    std::vector<b3gfx::DrawItem> draws;
    std::vector<size_t> order;

    void reset() {
        vertices.clear();
        indices.clear();
        draws.clear();
    }

    static float dot3(const float* m, const float* p) {
        return m[0]*p[0] + m[4]*p[1] + m[8]*p[2];
    }

    static b3gfx::Vertex transform(const b3asset::Vertex& src, const b3gfx::DrawItem& d) {
        const auto& c = d.car();
        b3gfx::Vertex v{};
        float n[3];
        for (int j = 0; j < 3; ++j) {
            v.pos[j] = dot3(d.model+j, src.pos) + d.model[12+j];
            n[j] = dot3(c.light+j, src.normal);
        }
        v.normal[1] = 1;
        v.uv[0] = src.uv[0];
        v.uv[1] = src.uv[1];
        float e = dot3(c.sh+3, n) + c.sh[15] - c.sh_k;
        for (int j = 0; j < 3; ++j)
            e += n[j]*(dot3(c.sh+j, n) + c.sh[12+j] + c.sh_k*n[j]);
        const float alpha = c.alpha_as ? 1.0f : std::clamp(c.fix / 128.f, 0.f, 1.f);
        v.rgba = std::uint32_t(255.f * alpha) << 24;
        for (int j = 0; j < 3; ++j) {
            float light = c.base[j] + e*(c.full[j]-c.base[j]);
            v.rgba |= std::uint32_t(std::clamp(light, 0.f, 255.f)) << (j*8);
        }
        return v;
    }

    void append(const b3asset::Model& model, std::vector<b3gfx::DrawItem>& out, size_t first) {
        order.clear();
        for (size_t i = first; i < out.size(); ++i) {
            const auto& d = out[i];
            if (d.shading != b3gfx::Shading::kCar || size_t(d.first_index)+d.index_count > model.indices.size())
                return;
            order.push_back(i);
        }
        // Keep the original order within each material. Glass follows the body.
        auto key = [&](size_t i) {
            const auto& c = out[i].car();
            return std::make_pair(c.glass || c.alpha_as || c.fix < 128.f, out[i].texture);
        };
        std::stable_sort(order.begin(), order.end(), [&](size_t i, size_t j) { return key(i) < key(j); });
        remap.assign(model.vertices.size(), ~0u);
        const size_t base = draws.size();
        for (size_t i : order) {
            const auto& src = out[i];
            auto blend = key(i).first ? b3gfx::Blend::kAlpha : b3gfx::Blend::kOpaque;
            if (draws.size() == base || draws.back().texture != src.texture || draws.back().blend != blend) {
                auto& d = draws.emplace_back();
                d.texture = src.texture;
                d.blend = blend;
                d.first_index = indices.size();
                d.lighting = 0;
                for (int j = 0; j < 3; ++j) d.tint[j] = 255.f/128.f;
            }
            const size_t start = vertices.size();
            for (size_t k = src.first_index; k < size_t(src.first_index)+src.index_count; ++k) {
                const auto vi = model.indices[k];
                if (vi >= remap.size()) continue;
                auto& dest = remap[vi];
                if (dest == ~0u || dest < start) {
                    dest = vertices.size();
                    vertices.push_back(transform(model.vertices[vi], src));
                }
                indices.push_back(dest);
                ++draws.back().index_count;
            }
        }
        out.resize(first);
    }

    void submit(b3gfx::Device& dev, std::vector<b3gfx::DrawItem>& out) {
        if (indices.empty()) return;
        dev.update_vertex_buffer(vb, vertices.data(), vertices.size());
        dev.update_index_buffer(ib, indices.data(), indices.size());
        static unsigned count;
        if (++count % 60 == 1)
            std::fprintf(stderr, "cars: %zu draws %zu vertices %zu triangles\n", draws.size(), vertices.size(), indices.size()/3);
        for (auto& d : draws) {
            d.vertices = vb;
            d.indices = ib;
            if (d.index_count) out.push_back(std::move(d));
        }
    }
};
