#include "../../PlayerUILayers.hpp"
#include "../../GraphicsBackend.hpp"
#ifdef CANIS_WEBGPU_PREVIEW
#include <Canis/WebGPUPreview.hpp>
#include "EditorViewport.hpp"
#include "EditorGPU.hpp"
#include <Canis/ECS/Systems/MeshRenderer3DSystem.hpp>
#include "../../SceneGrid.hpp"
#endif
#include <Canis/ECS/Systems/SpriteRenderer2DSystem.hpp>
#include <Canis/RenderMetrics.hpp>
#include <Canis/TileMap2D.hpp>

#include <vector>
#include <algorithm>
#include <cfloat>
#include <cmath>

#include <Canis/Math.hpp>
#include <Canis/Time.hpp>
#include <Canis/Components.hpp>
#include <Canis/Scene.hpp>
#include <Canis/Shader.hpp>
#include <Canis/Window.hpp>
#include <Canis/AssetHandle.hpp>
#include <Canis/AssetManager.hpp>

#include <Canis/OpenGL.hpp>

namespace Canis
{
    void SpriteRenderer2DSystem::DrawTileMap(TileMap2D& map, float opacity)
    {
        if (!map.active || map.tileSize <= 0 || map.atlasColumns <= 0) return;
        const GLTexture texture = map.GetAtlasTexture().texture;
        if (!texture.id || texture.width <= 0 || texture.height <= 0) return;
        const float side = float(map.tileSize);
        const Vector2 uvSize(side / texture.width, side / texture.height);
        const int atlasRows = texture.height / map.tileSize;
        const int usableColumns = texture.width / map.tileSize;
        const Color tint(1, 1, 1, opacity);
        for (int row = 0; row < map.rows; ++row)
        {
            for (int column = 0; column < map.columns; ++column)
            {
                const int cell = map.GetCell(column, row);
                if (cell <= 0) continue;
                const int atlasX = (cell - 1) % map.atlasColumns;
                const int atlasY = (cell - 1) / map.atlasColumns;
                if (atlasX >= usableColumns || atlasY >= atlasRows) continue;
                // The sprite shader flips V at sampling time; atlas rows start at the top.
                const Vector4 uv(atlasX * uvSize.x, 1.f - (atlasY + 1) * uvSize.y, uvSize);
                Draw(Vector4((column + .5f) * side, -(row + .5f) * side, side, side),
                     uv, texture, 0, tint, 0, Vector2(0));
            }
        }
    }

    void SpriteRenderer2DSystem::DrawText(
        Entity* _entity,
        RectLayout* _transform,
        Text* _text,
        const Vector2& _position,
        const Vector2& _size,
        const Vector2& _rectMin,
        const Vector2& _scale,
        float _depth,
        float _rotation)
    {
        if (_entity == nullptr || _transform == nullptr || _text == nullptr || _text->assetId < 0)
            return;

        TextAsset* font = AssetManager::GetText(_text->assetId);

        if (font == nullptr || _text->text.empty())
            return;

        Color color = _text->color;
        color.a *= _transform->GetOpacity();
        const float scaleX = std::abs(_scale.x);
        const float scaleY = std::abs(_scale.y);
        const Vector2 rectSize = _size;
        const Vector2 rectMin = _rectMin + _transform->originOffset;
        const float maxWidth = rectSize.x;
        const bool wrap = (_text->horizontalBoundary == TextBoundary::WRAP) && (maxWidth > 0.0f);
        const float wrapWidth = (maxWidth > 0.0f) ? maxWidth : 0.0f;

        float lineHeight = 0.0f;
        for (unsigned char c = 32; c < 127; c++)
            lineHeight = std::max(lineHeight, (float)font->characters[c].sizeY * scaleY);

        if (lineHeight <= 0.0f)
            lineHeight = 16.0f * std::max(scaleY, 1.0f);

        std::vector<float> lineWidths = {};
        lineWidths.reserve(8);
        float currentLineWidth = 0.0f;

        for (const unsigned char c : _text->text)
        {
            if (c == '\n')
            {
                lineWidths.push_back(currentLineWidth);
                currentLineWidth = 0.0f;
                continue;
            }

            if (c < 32 || c >= 127)
                continue;

            const float advance = (font->characters[c].advance >> 6) * scaleX;

            if (wrap && currentLineWidth > 0.0f && (currentLineWidth + advance) > wrapWidth)
            {
                lineWidths.push_back(currentLineWidth);
                currentLineWidth = 0.0f;
            }

            currentLineWidth += advance;
        }

        lineWidths.push_back(currentLineWidth);

        float layoutWidth = 0.0f;
        for (float width : lineWidths)
            layoutWidth = std::max(layoutWidth, width);

        const float layoutHeight = std::max(lineHeight, lineHeight * (float)lineWidths.size());

        if ((_text->_status & BIT::ONE) > 0)
        {
            const bool canResizeWidth = _transform->anchorMin.x == _transform->anchorMax.x;
            const bool canResizeHeight = _transform->anchorMin.y == _transform->anchorMax.y;

            if (_text->horizontalBoundary == TextBoundary::TB_OVERFLOW && canResizeWidth && scaleX != 0.0f)
                _transform->size.x = layoutWidth / std::abs(scaleX);
            if (canResizeHeight && scaleY != 0.0f)
                _transform->size.y = layoutHeight / std::abs(scaleY);
            _text->_status &= ~BIT::ONE;
        }

        auto computeLineStart = [&](float _lineWidth) -> float
        {
            if (_text->alignment == TextAlignment::RIGHT)
                return rectMin.x + rectSize.x - _lineWidth;
            if (_text->alignment == TextAlignment::CENTER)
            {
                const float inset = (rectSize.x - _lineWidth) * 0.5f;
                // Keep centered bitmap strikes on the label's pixel grid.
                return rectMin.x + (font->UsesFixedStrike() ? std::trunc(inset) : inset);
            }
            return rectMin.x;
        };

        const Vector2 textRotationPivot = _position + _transform->rotationOriginOffset;

        i32 lineIndex = 0;
        float x = computeLineStart(lineWidths[0]);
        float y = rectMin.y + ((rectSize.y + layoutHeight) * 0.5f) - lineHeight;

        for (const unsigned char c : _text->text)
        {
            if (c == '\n')
            {
                lineIndex++;
                if (lineIndex >= (i32)lineWidths.size())
                    break;
                x = computeLineStart(lineWidths[lineIndex]);
                y -= lineHeight;
                continue;
            }

            if (c < 32 || c >= 127)
                continue;

            Character ch = font->characters[c];
            const float advance = (ch.advance >> 6) * scaleX;

            if (wrap && (x + advance) > (computeLineStart(lineWidths[lineIndex]) + wrapWidth))
            {
                lineIndex++;
                if (lineIndex >= (i32)lineWidths.size())
                    break;
                x = computeLineStart(lineWidths[lineIndex]);
                y -= lineHeight;
            }

            const float xpos = x + (ch.imageBearing.x * scaleX);
            const float ypos = y - ((ch.imageSize.y - ch.imageBearing.y) * scaleY);
            const float w = ch.imageSize.x * scaleX;
            const float h = ch.imageSize.y * scaleY;

            if (w > 0.0f && h > 0.0f)
            {
                const float uvY = 1.0f - ch.atlasPos.y - ch.atlasSize.y;
                DrawUI(
                    Vector4(xpos, ypos, w, h),
                    Vector4(ch.atlasPos.x, uvY, ch.atlasSize.x, ch.atlasSize.y),
                    GLTexture{font->GetTexture(), 0, 0},
                    _depth,
                    color,
                    _rotation,
                    Vector2(0.0f),
                    textRotationPivot,
                    font->IsSignedDistance());
            }

            x += advance;
        }
    }

    SpriteRenderer2DSystem::~SpriteRenderer2DSystem()
    {
        for (int i = 0; i < glyphs.size(); i++)
            delete glyphs[i];

        glyphs.clear();
    }

    void SpriteRenderer2DSystem::SortGlyphs()
    {
        switch (glyphSortType)
        {
        case GlyphSortType::BACK_TO_FRONT:
            std::stable_sort(glyphs.begin(), glyphs.begin() + glyphsCurrentIndex, CompareFrontToBack);
            break;
        case GlyphSortType::FRONT_TO_BACK:
            std::stable_sort(glyphs.begin(), glyphs.begin() + glyphsCurrentIndex, CompareBackToFront);
            break;
        case GlyphSortType::TEXTURE:
            std::stable_sort(glyphs.begin(), glyphs.begin() + glyphsCurrentIndex, CompareTexture);
            break;
        default:
            break;
        }
    }

    void SpriteRenderer2DSystem::CreateRenderBatches()
    {
        // World, camera and overlay passes share one high-water allocation.
        // The active prefix alone belongs to this pass.
        const int gSize = static_cast<int>(glyphsCurrentIndex);
        if (!GraphicsBackend::webGPUOnly && indices.size() < gSize * 6)
        {
            indices.resize(gSize * 6);
            int ci = 0;
            int cv = 0;
            int size = gSize * 6;
            while (ci < size)
            {
                cv += 4;
                indices[ci++] = cv - 4;
                indices[ci++] = cv - 3;
                indices[ci++] = cv - 1;
                indices[ci++] = cv - 3;
                indices[ci++] = cv - 2;
                indices[ci++] = cv - 1;
            }
            // Every quad has the same topology. Grow the index buffer only
            // when a larger pass arrives; the smaller passes reuse its prefix.
            glBindVertexArray(vao);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * sizeof(unsigned int), indices.data(), GL_STATIC_DRAW);
            glBindVertexArray(0);
        }

        if (vertices.size() < gSize * 4)
            vertices.resize(gSize * 4);

        if (gSize == 0)
            return;

        int offset = 0;
        int cv = 0; // current vertex
        spriteRenderBatch.emplace_back(offset, 4, glyphs[0]->textureId, glyphs[0]->sdfText);

        vertices[cv++] = glyphs[0]->topRight;
        vertices[cv++] = glyphs[0]->bottomRight;
        vertices[cv++] = glyphs[0]->bottomLeft;
        vertices[cv++] = glyphs[0]->topLeft;

        offset += 4;
        for (int cg = 1; cg < gSize; cg++)
        {
            if (glyphs[cg]->textureId != glyphs[cg - 1]->textureId || glyphs[cg]->sdfText != glyphs[cg - 1]->sdfText)
            {
                spriteRenderBatch.emplace_back(offset, 4, glyphs[cg]->textureId, glyphs[cg]->sdfText);
            }
            else
            {
                spriteRenderBatch.back().numVertices += 4;
            }

            vertices[cv++] = glyphs[cg]->topRight;
            vertices[cv++] = glyphs[cg]->bottomRight;
            vertices[cv++] = glyphs[cg]->bottomLeft;
            vertices[cv++] = glyphs[cg]->topLeft;

            offset += 4;
        }

        if (GraphicsBackend::webGPUOnly) return;
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, gSize * 4 * sizeof(SpriteVertex), vertices.data(), GL_STREAM_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }

    void SpriteRenderer2DSystem::Begin(GlyphSortType sortType)
    {
        glyphSortType = sortType;
        spriteRenderBatch.clear();
        glyphsCurrentIndex = 0;
    }

    void SpriteRenderer2DSystem::End()
    {
        // Keep a modest pool across passes without retaining huge one-off tile maps.
        const size_t keep = std::max<size_t>(glyphsCurrentIndex, 4096);
        while (glyphs.size() > keep)
        {
            delete glyphs.back();
            glyphs.pop_back();
        }
        SortGlyphs();
        CreateRenderBatches();
    }

    void SpriteRenderer2DSystem::DrawUI(const Vector4 &destRect, const Vector4 &uvRect, const GLTexture &texture, float depth, const Color &color, const float &angle, const Vector2 &origin, const Vector2 &rotationOriginOffset, bool sdfText)
    {
        Glyph *newGlyph;

        if (glyphsCurrentIndex < glyphs.size())
        {
            newGlyph = glyphs[glyphsCurrentIndex];
        }
        else
        {
            newGlyph = new Glyph;
            glyphs.push_back(newGlyph);
        }

        Vector2 topLeft(destRect.x + origin.x, destRect.y + origin.y + destRect.w);
        Vector2 bottomLeft(destRect.x + origin.x, destRect.y + origin.y);
        Vector2 bottomRight(destRect.x + origin.x + destRect.z, destRect.y + origin.y);
        Vector2 topRight(destRect.x + origin.x + destRect.z, destRect.y + origin.y + destRect.w);

         /*

         Vector2 topLeft(origin.x, origin.y + destRect.w);
        Vector2 bottomLeft(origin.x, origin.y);
        Vector2 bottomRight(origin.x + destRect.z, origin.y);
        Vector2 topRight(origin.x + destRect.z, origin.y + destRect.w);
        
        newGlyph->topLeft.position.x = destRect.x;
        newGlyph->topLeft.position.y = destRect.y + destRect.w;
        newGlyph->topLeft.position.z = depth;
        newGlyph->topLeft.color = color;
        newGlyph->topLeft.uv = Vector2(uvRect.x, uvRect.y + uvRect.w);

        newGlyph->bottomLeft.position.x = destRect.x;
        newGlyph->bottomLeft.position.y = destRect.y;
        newGlyph->bottomLeft.position.z = depth;
        newGlyph->bottomLeft.color = color;
        newGlyph->bottomLeft.uv = Vector2(uvRect.x, uvRect.y);

        newGlyph->bottomRight.position.x = destRect.x + destRect.z;
        newGlyph->bottomRight.position.y = destRect.y;
        newGlyph->bottomRight.position.z = depth;
        newGlyph->bottomRight.color = color;
        newGlyph->bottomRight.uv = Vector2(uvRect.x + uvRect.z, uvRect.y);

        newGlyph->topRight.position.x = destRect.x + destRect.z;
        newGlyph->topRight.position.y = destRect.y + destRect.w;
        newGlyph->topRight.position.z = depth;
        newGlyph->topRight.color = color;
        newGlyph->topRight.uv = Vector2(uvRect.x + uvRect.z, uvRect.y + uvRect.w);*/

        if (angle != 0.0f)
        {
            RotatePointAroundPivot(topLeft, rotationOriginOffset, -angle);
            RotatePointAroundPivot(bottomLeft, rotationOriginOffset, -angle);
            RotatePointAroundPivot(bottomRight, rotationOriginOffset, -angle);
            RotatePointAroundPivot(topRight, rotationOriginOffset, -angle);
        }

        newGlyph->textureId = texture.id;
        newGlyph->sdfText = sdfText;
        newGlyph->depth = depth;
        newGlyph->angle = -angle;

        newGlyph->topLeft.position.x = topLeft.x;
        newGlyph->topLeft.position.y = topLeft.y;
        newGlyph->topLeft.position.z = depth;
        newGlyph->topLeft.color = color;
        newGlyph->topLeft.uv = Vector2(uvRect.x, uvRect.y + uvRect.w);

        newGlyph->bottomLeft.position.x = bottomLeft.x;
        newGlyph->bottomLeft.position.y = bottomLeft.y;
        newGlyph->bottomLeft.position.z = depth;
        newGlyph->bottomLeft.color = color;
        newGlyph->bottomLeft.uv = Vector2(uvRect.x, uvRect.y);

        newGlyph->bottomRight.position.x = bottomRight.x;
        newGlyph->bottomRight.position.y = bottomRight.y;
        newGlyph->bottomRight.position.z = depth;
        newGlyph->bottomRight.color = color;
        newGlyph->bottomRight.uv = Vector2(uvRect.x + uvRect.z, uvRect.y);

        newGlyph->topRight.position.x = topRight.x;
        newGlyph->topRight.position.y = topRight.y;
        newGlyph->topRight.position.z = depth;
        newGlyph->topRight.color = color;
        newGlyph->topRight.uv = Vector2(uvRect.x + uvRect.z, uvRect.y + uvRect.w);
        
        glyphsCurrentIndex++;
    }

    void SpriteRenderer2DSystem::Draw(const Vector4 &destRect, const Vector4 &uvRect, const GLTexture &texture, const float &depth, const Color &color, const float &angle, const Vector2 &origin)
    {
        Glyph *newGlyph;

        if (glyphsCurrentIndex < glyphs.size())
        {
            newGlyph = glyphs[glyphsCurrentIndex];
        }
        else
        {
            newGlyph = new Glyph;
            glyphs.push_back(newGlyph);
        }

        newGlyph->textureId = texture.id;
        newGlyph->sdfText = false;
        newGlyph->depth = depth;
        newGlyph->angle = angle;

        Vector2 halfDims(destRect.z / 2.0f, destRect.w / 2.0f);

        Vector2 topLeft(-halfDims.x + origin.x, halfDims.y + origin.y);
        Vector2 bottomLeft(-halfDims.x + origin.x, -halfDims.y + origin.y);
        Vector2 bottomRight(halfDims.x + origin.x, -halfDims.y + origin.y);
        Vector2 topRight(halfDims.x + origin.x, halfDims.y + origin.y);

        if (angle != 0.0f)
        {
            float cAngle = cos(angle);
            float sAngle = sin(angle);
            RotatePoint(topLeft, cAngle, sAngle);
            RotatePoint(bottomLeft, cAngle, sAngle);
            RotatePoint(bottomRight, cAngle, sAngle);
            RotatePoint(topRight, cAngle, sAngle);
        }

        // Glyph

        // newGlyph->topLeft.position = Vector3(topLeft.x + destRect.x, topLeft.y + destRect.y, depth);
        newGlyph->topLeft.position.x = topLeft.x + destRect.x;
        newGlyph->topLeft.position.y = topLeft.y + destRect.y;
        newGlyph->topLeft.position.z = depth;
        newGlyph->topLeft.color = color;
        newGlyph->topLeft.uv.x = uvRect.x;
        newGlyph->topLeft.uv.y = uvRect.y + uvRect.w;

        // newGlyph->bottomLeft.position = Vector3(bottomLeft.x + destRect.x, bottomLeft.y + destRect.y, depth);
        newGlyph->bottomLeft.position.x = bottomLeft.x + destRect.x;
        newGlyph->bottomLeft.position.y = bottomLeft.y + destRect.y;
        newGlyph->bottomLeft.position.z = depth;
        newGlyph->bottomLeft.color = color;
        // newGlyph->bottomLeft.uv = Vector2(uvRect.x, uvRect.y);
        newGlyph->bottomLeft.uv.x = uvRect.x;
        newGlyph->bottomLeft.uv.y = uvRect.y;

        // newGlyph->bottomRight.position = Vector3(bottomRight.x + destRect.x, bottomRight.y + destRect.y, depth);
        newGlyph->bottomRight.position.x = bottomRight.x + destRect.x;
        newGlyph->bottomRight.position.y = bottomRight.y + destRect.y;
        newGlyph->bottomRight.position.z = depth;
        newGlyph->bottomRight.color = color;
        // newGlyph->bottomRight.uv = Vector2(uvRect.x + uvRect.z, uvRect.y);
        newGlyph->bottomRight.uv.x = uvRect.x + uvRect.z;
        newGlyph->bottomRight.uv.y = uvRect.y;

        // newGlyph->topRight.position = Vector3(topRight.x + destRect.x, topRight.y + destRect.y, depth);
        newGlyph->topRight.position.x = topRight.x + destRect.x;
        newGlyph->topRight.position.y = topRight.y + destRect.y;
        newGlyph->topRight.position.z = depth;
        newGlyph->topRight.color = color;
        // newGlyph->topRight.uv = Vector2(uvRect.x + uvRect.z, uvRect.y + uvRect.w);
        newGlyph->topRight.uv.x = uvRect.x + uvRect.z;
        newGlyph->topRight.uv.y = uvRect.y + uvRect.w;

        glyphsCurrentIndex++;
    }

    void SpriteRenderer2DSystem::SpriteRenderBatch(bool use2DCamera, const Matrix4* overrideProjection)
    {
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
        spriteShader->Use();
        spriteShader->SetFloat("TIME", m_time);
        glBindVertexArray(vao);

        Matrix4 projection = Matrix4(1.0f);

        if (overrideProjection != nullptr) {
            projection = *overrideProjection;
        } else if (use2DCamera) {
            camera2D->UpdateMatrix();
            projection = camera2D->GetCameraMatrix();
        } else {
            projection = glm::ortho(0.0f, static_cast<float>(window->GetScreenWidth()), 0.0f, static_cast<float>(window->GetScreenHeight()), 0.0f, 100.0f);
        }

        spriteShader->SetMat4("P", projection);

        for (int i = 0; i < spriteRenderBatch.size(); i++)
        {
            glBindTexture(GL_TEXTURE_2D, spriteRenderBatch[i].texture);
            spriteShader->SetBool("sdfText", spriteRenderBatch[i].sdfText);
#ifdef CANIS_WEBGPU_PREVIEW
            const auto &batch = spriteRenderBatch[i];
            WebGPU::Preview::sprites(vertices.data() + batch.offset, batch.numVertices, projection,
                                     batch.texture, batch.sdfText);
#endif

            glDrawElements(GL_TRIANGLES, (spriteRenderBatch[i].numVertices / 4) * 6, GL_UNSIGNED_INT, (void *)((spriteRenderBatch[i].offset / 4) * 6 * sizeof(unsigned int))); // spriteRenderBatch[i].offset, spriteRenderBatch[i].numVertices);
        }

        glBindVertexArray(0);
        spriteShader->UnUse();
    }

    void SpriteRenderer2DSystem::CreateVertexArray()
    {
        if (vao == 0)
            glGenVertexArrays(1, &vao);

        glBindVertexArray(vao);

        if (vbo == 0)
            glGenBuffers(1, &vbo);

        glBindBuffer(GL_ARRAY_BUFFER, vbo);

        if (ebo == 0)
        {
            glGenBuffers(1, &ebo);
            indices.clear();
        }

        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);

        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glEnableVertexAttribArray(2);

        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(SpriteVertex), (void *)0);
        // color
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(SpriteVertex), (void *)(3 * sizeof(float)));
        // uv
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(SpriteVertex), (void *)(7 * sizeof(float)));

        glBindVertexArray(0);
    }

    void SpriteRenderer2DSystem::SetSort(GlyphSortType _sortType)
    {
        glyphSortType = _sortType;
    }

    void SpriteRenderer2DSystem::Create()
    {
        if (GraphicsBackend::webGPUOnly) return;
        int id = AssetManager::LoadShader("assets/shaders/sprite");
        Canis::Shader *shader = AssetManager::Get<Canis::ShaderAsset>(id)->GetShader();

        if (!shader->IsLinked())
        {
            Debug::Log("Link");
            shader->AddAttribute("vertexPosition");
            shader->AddAttribute("vertexColor");
            shader->AddAttribute("vertexUV");

            shader->Link();
        }

        spriteShader = shader;

        CreateVertexArray();
    }

    void SpriteRenderer2DSystem::Ready()
    {
        // No cached views required.
    }

    void SpriteRenderer2DSystem::Update(entt::registry &_registry, float _deltaTime)
    {
        RenderLayers(_registry, _deltaTime, false, false);
    }

    void SpriteRenderer2DSystem::RenderWorldUI(entt::registry &_registry, float _deltaTime)
    {
        RenderLayers(_registry, _deltaTime, true, false);
    }

    void SpriteRenderer2DSystem::RenderScreenSpaceUI(entt::registry &_registry)
    {
        RenderLayers(_registry, 0.f, false, true);
    }

    void SpriteRenderer2DSystem::RenderLayers(entt::registry &_registry, float _deltaTime, bool _worldOnly, bool _screenOnly)
    {
        RenderMetrics::Scope timing("Sprites and UI");
        m_time += _deltaTime;
        if (_registry.view<RectLayout>().empty()) return;
        
        bool native = false;
#ifdef CANIS_WEBGPU_PREVIEW
        auto *grid = _registry.ctx().find<SceneGrid>();
        const bool scenePass = grid && grid->scenePass && (!_screenOnly || scene->HasEditorCamera2DOverride());
        if (grid)
        {
            auto &target = scenePass ? grid->sceneImage : grid->gameImage;
            // UI-only scenes have no mesh pass to allocate and clear the target.
            // Never replace an authored 3D fallback with an empty framebuffer.
            if (!target && grid->requested && !_screenOnly && WebGPU::editorActive() &&
                !scene->GetSystem<MeshRenderer3DSystem>())
            {
                WebGPU::ViewportFrame frame;
                const auto bg = window->GetClearColor();
                frame.clear = {bg.r, bg.g, bg.b, 1};
                target = WebGPU::drawViewport(scenePass, window->GetScreenWidth(),
                                              window->GetScreenHeight(), frame);
            }
            native = target != 0;
        }
#endif
        if (!native && GraphicsBackend::webGPUOnly) return;
        if (!native)
        {
            glEnable(GL_DEPTH_TEST);
            glEnable(GL_BLEND);
            // Preserve destination coverage when compositing translucent UI.
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            glDepthFunc(GL_LESS);
        }

        bool cameraFound = false;
        bool editorCameraOverride = scene->HasEditorCamera2DOverride();
        const bool editor3DOverride = scene->HasEditorCamera3DOverride();
        const bool vrCamera = scene->GetVRCamera().enabled;
        const bool renderScreenSpaceUi = !editor3DOverride && !vrCamera;
        const bool renderWorldSpaceUi = !_screenOnly && (vrCamera || !editorCameraOverride);
        Matrix4 overrideProjection = Matrix4(1.0f);
        camera2D = nullptr;

        auto cameraView = _registry.view<Camera2D>();
        for (const entt::entity entityHandle : cameraView)
        {
            camera2D = &cameraView.get<Camera2D>(entityHandle);
            cameraFound = true;
            break;
        }

        if (editorCameraOverride)
        {
            cameraFound = true;
            overrideProjection = scene->GetEditorCamera2DMatrix();
        }

        float halfWidth = window->GetScreenWidth() / 2.0f;
        float halfHeight = window->GetScreenHeight() / 2.0f;
        const bool fittedCamera = camera2D && !editorCameraOverride && camera2D->HasLogicalViewport();
        Vector2 cameraHalf = fittedCamera
            ? camera2D->logicalSize * (0.5f / Max(std::abs(camera2D->GetScale()), .0001f))
            : Vector2(halfWidth, halfHeight);
        Vector2 camPos;

        if (editorCameraOverride)
        {
            // The Scene camera pans in screen pixels and applies zoom to world
            // coordinates. Derive its world bounds from the same XY projection
            // used to draw, including editor previews with no invertible Z axis.
            const glm::mat2 clipFromWorld{Vector2(overrideProjection[0]), Vector2(overrideProjection[1])};
            if (std::abs(glm::determinant(clipFromWorld)) > 1.e-12f)
            {
                const glm::mat2 worldFromClip = glm::inverse(clipFromWorld);
                camPos = worldFromClip * -Vector2(overrideProjection[3]);
                cameraHalf = glm::abs(worldFromClip[0]) + glm::abs(worldFromClip[1]);
            }
            else
            {
                camPos = Vector2(0);
                cameraHalf = Vector2(FLT_MAX);
            }
        }
        else if (cameraFound)
            camPos = camera2D->GetPosition();
        else
            camPos = Vector2(0.0f);

        auto renderView = _registry.view<RectLayout>();
        auto transforms = _registry.view<Transform>();
        auto canvases = _registry.view<Canvas>();
        auto metadata = _registry.view<EntityMetadata>();
        // The entity storage index is dense and stable while drawing. Avoid
        // repeated scene lookups for each child and for the fallback passes.
        const auto &entities = _registry.storage<entt::entity>();
        std::vector<uint8_t> visited(entities.size());
        auto wasVisited = [&](Entity* entity) {
            return visited[entities.index(entity->GetHandle())] != 0;
        };

        // Collect once in hierarchy order. Each pass filters the same list so
        // nested canvases can change modes without re-walking hidden menus.
        auto *player = _registry.ctx().find<PlayerUILayers>();
        const bool combined = player && player->combined;
        struct Item { Entity* entity; RectLayout* layout; unsigned int mode; bool depthTest; bool screen; };
        std::vector<Item> items;
        auto collectTree = [&](auto&& self, Entity* entity, const Canvas* inherited, bool ancestorsActive,
                               bool root) -> void
        {
            if (!entity || wasVisited(entity))
                return;
            visited[entities.index(entity->GetHandle())] = 1;

            const auto handle = entity->GetHandle();
            if (!transforms.contains(handle)) return;
            auto* spatial = &transforms.get<Transform>(handle);
            if (!ancestorsActive)
            {
                for (auto child : spatial->children)
                    self(self, child.TryGet(), nullptr, false, false);
                return;
            }
            auto* layout = renderView.contains(handle) ? &renderView.get<RectLayout>(handle) : nullptr;
            const auto* canvas = canvases.contains(handle) ? &canvases.get<Canvas>(handle) : nullptr;
            bool active = spatial->active && spatial->qualityActive && metadata.get<EntityMetadata>(handle).active &&
                          (!layout || layout->active) && (!canvas || canvas->active);
            if (root && layout)
            {
                active = layout->IsActiveInHierarchy();
                canvas = layout->GetCanvas();
            }
            else if (!canvas)
                canvas = inherited;
            if (layout && active && _registry.any_of<Sprite2D, Text, TileMap2D>(entity->GetHandle()))
            {
                const auto mode = canvas ? canvas->renderMode : CanvasRenderMode::SCREEN_SPACE_CAMERA;
                const bool screen = canvas && mode != CanvasRenderMode::WORLD_SPACE;
                if ((!_worldOnly || !screen) && (!_screenOnly || screen))
                    items.push_back({entity, layout, mode, !canvas || canvas->depthTest, screen});
            }
            for (auto child : spatial->children)
                self(self, child.TryGet(), canvas, active, false);
        };

        auto collectRoot = [&](Entity* _entity) -> void
        {
            collectTree(collectTree, _entity, nullptr, true, true);
        };

        auto canvasView = _registry.view<Canvas, RectLayout>();
        for (const entt::entity entityHandle : canvasView)
        {
            Canvas &canvas = canvasView.get<Canvas>(entityHandle);
            RectLayout &transform = canvasView.get<RectLayout>(entityHandle);
            Entity *entity = transform.entity;
            if (entity == nullptr || wasVisited(entity))
                continue;

            if (transform.GetParent() && transform.GetParent().HasComponent<RectLayout>() && transform.GetParent().GetComponent<RectLayout>().GetCanvas() == &canvas)
                continue;

            collectRoot(entity);
        }

        // Only canvas roots participate in the world-space pass. Standalone
        // rectangles are ordinary camera sprites when no canvas owns them.
        const auto canvasItemCount = items.size();
        if (renderScreenSpaceUi)
        {
            for (const entt::entity entityHandle : renderView)
            {
                RectLayout &transform = renderView.get<RectLayout>(entityHandle);
                Entity *entity = transform.entity;
                if (entity == nullptr || wasVisited(entity))
                    continue;

                if (transform.GetParent() && transform.GetParent().HasComponent<RectLayout>() && transform.GetParent().GetComponent<RectLayout>().GetCanvas() == transform.GetCanvas())
                    continue;

                collectRoot(entity);
            }

            for (const entt::entity entityHandle : renderView)
            {
                RectLayout &transform = renderView.get<RectLayout>(entityHandle);
                Entity *entity = transform.entity;
                if (entity == nullptr || wasVisited(entity))
                    continue;

                collectRoot(entity);
            }
        }

        auto renderPass = [&](unsigned int _renderMode, const Matrix4* _projectionOverride,
                              bool _useCameraProjection, bool _depthTest = true, bool screenCamera = false) -> void
        {
            const bool overlay = _renderMode == CanvasRenderMode::SCREEN_SPACE_OVERLAY ||
                                 ((_screenOnly || screenCamera) && _renderMode == CanvasRenderMode::SCREEN_SPACE_CAMERA);
            const bool ignoreDepth = overlay || !_depthTest;
            // Positive UI depth is closer to the viewer. Paint distant layers
            // first, then foregrounds, independently of the scene depth buffer.
            Begin(ignoreDepth ? GlyphSortType::BACK_TO_FRONT : glyphSortType);

            const auto count = _renderMode == CanvasRenderMode::WORLD_SPACE ? canvasItemCount : items.size();
            for (std::size_t i = 0; i < count; ++i)
            {
                const auto& item = items[i];
                if (combined && _renderMode == CanvasRenderMode::SCREEN_SPACE_CAMERA && item.screen != screenCamera)
                    continue;
                if (item.mode != _renderMode ||
                    (_renderMode == CanvasRenderMode::WORLD_SPACE && item.depthTest != _depthTest))
                    continue;
                Entity* _entity = item.entity;
                RectLayout& transform = *item.layout;
                Sprite2D* sprite = _registry.try_get<Sprite2D>(_entity->GetHandle());
                Text* text = _registry.try_get<Text>(_entity->GetHandle());

                const Vector2 localSize = transform.GetLogicalSize();
                const unsigned int firstGlyph = glyphsCurrentIndex;
                bool visible = sprite != nullptr;
                if (sprite && _renderMode == CanvasRenderMode::SCREEN_SPACE_CAMERA)
                {
                    const auto resolved = transform.GetLayout();
                    visible = resolved.pivotPosition.x > camPos.x - resolved.size.x - cameraHalf.x &&
                              resolved.pivotPosition.x < camPos.x + resolved.size.x + cameraHalf.x &&
                              resolved.pivotPosition.y > camPos.y - resolved.size.y - cameraHalf.y &&
                              resolved.pivotPosition.y < camPos.y + resolved.size.y + cameraHalf.y;
                }
                if (visible)
                {
                    Color color = sprite->color;
                    color.a *= transform.GetOpacity();
                    auto pivot = transform.pivot;
                    if (auto* animation = _registry.try_get<SpriteAnimation>(_entity->GetHandle()))
                        pivot = animation->EffectivePivot(pivot, sprite->flipX, sprite->flipY);
                    Draw(Vector4(0, 0, localSize.x, localSize.y), sprite->uv,
                         sprite->textureHandle.texture, 0, color, 0,
                         (Vector2(.5f) - pivot) * localSize + transform.originOffset);
                }
                if (auto* map = _registry.try_get<TileMap2D>(_entity->GetHandle()))
                    DrawTileMap(*map, transform.GetOpacity());
                if (text)
                    DrawText(_entity, &transform, text, Vector2(0), localSize, -transform.pivot * localSize,
                             Vector2(1), 0, 0);
                // Sprites and glyphs share the exact Transform matrix used by
                // 3D components, including anchors, rotation and world canvases.
                if (firstGlyph == glyphsCurrentIndex) continue;
                const Matrix4 model = transform.Spatial().GetModelMatrix();
                for (unsigned int index = firstGlyph; index < glyphsCurrentIndex; ++index)
                {
                    auto* glyph = glyphs[index];
                    glyph->depth = model[3].z;
                    for (auto* vertex : {&glyph->topLeft, &glyph->bottomLeft, &glyph->bottomRight, &glyph->topRight})
                        vertex->position = Vector3(model * Vector4(vertex->position, 1));
                }
            }

            End();
            if (spriteRenderBatch.empty()) return;
#ifdef CANIS_WEBGPU_PREVIEW
            if (native)
            {
                auto projection = glm::ortho(0.f,float(window->GetScreenWidth()),0.f,float(window->GetScreenHeight()),0.f,100.f);
                if (_projectionOverride) projection=*_projectionOverride;
                else if (_useCameraProjection) { camera2D->UpdateMatrix(); projection=camera2D->GetCameraMatrix(); }
                if (_useCameraProjection && fittedCamera)
                {
                    const float w = window->GetScreenWidth(), h = window->GetScreenHeight();
                    const auto box = camera2D->GetPixelViewport(int(w), int(h));
                    auto fit = Matrix4(1.f);
                    fit[0][0] = box.z / w;
                    fit[1][1] = box.w / h;
                    fit[3][0] = (2 * box.x + box.z) / w - 1;
                    fit[3][1] = (2 * box.y + box.w) / h - 1;
                    projection = fit * projection;
                }
                std::vector<WebGPU::Sprite> data;
                std::vector<uint32_t> counts;
                std::vector<std::shared_ptr<WebGPU::MaterialImage>> images;
                data.reserve(glyphsCurrentIndex*4);
                counts.reserve(spriteRenderBatch.size());
                images.reserve(spriteRenderBatch.size());
                for (const auto &batch : spriteRenderBatch)
                {
                    auto image=WebGPU::spriteImage(batch.texture);
                    if (!image && !GraphicsBackend::webGPUOnly && glIsTexture(batch.texture))
                    {
                        // Runtime-created textures have no file or atlas owner.
                        GLint old=0, w=0, h=0;
                        glGetIntegerv(GL_TEXTURE_BINDING_2D,&old);
                        glBindTexture(GL_TEXTURE_2D,batch.texture);
                        glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_WIDTH,&w);
                        glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_HEIGHT,&h);
                        if (w>0 && h>0 && w<=8192 && h<=8192)
                        {
                            std::vector<uint8_t> rgba(size_t(w)*h*4);
                            GLint pack, row, rows, pixels, buffer;
                            glGetIntegerv(GL_PACK_ALIGNMENT,&pack);
                            glGetIntegerv(GL_PACK_ROW_LENGTH,&row);
                            glGetIntegerv(GL_PACK_SKIP_ROWS,&rows);
                            glGetIntegerv(GL_PACK_SKIP_PIXELS,&pixels);
                            glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&buffer);
                            glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
                            glPixelStorei(GL_PACK_ALIGNMENT,1);
                            glPixelStorei(GL_PACK_ROW_LENGTH,0);
                            glPixelStorei(GL_PACK_SKIP_ROWS,0);
                            glPixelStorei(GL_PACK_SKIP_PIXELS,0);
                            glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,rgba.data());
                            glPixelStorei(GL_PACK_ALIGNMENT,pack);
                            glPixelStorei(GL_PACK_ROW_LENGTH,row);
                            glPixelStorei(GL_PACK_SKIP_ROWS,rows);
                            glPixelStorei(GL_PACK_SKIP_PIXELS,pixels);
                            glBindBuffer(GL_PIXEL_PACK_BUFFER,buffer);
                            image=WebGPU::uploadMaterialImage(WebGPU::editorDevice(),w,h,rgba.data());
                        }
                        glBindTexture(GL_TEXTURE_2D,old);
                    }
                    images.push_back(image);
                    counts.push_back(batch.numVertices/4*6);
                    for (int i=0; i<batch.numVertices; ++i)
                    {
                        const auto &v=vertices[batch.offset+i];
                        const auto p=projection*Vector4(v.position,1.f);
                        // Match sprite.vs for both atlas glyphs and ordinary sprites.
                        data.push_back({{p.x,p.y,(p.z+p.w)*.5f,p.w},
                            {v.color.r,v.color.g,v.color.b,v.color.a},{v.uv.x,1.f-v.uv.y},float(batch.sdfText)});
                    }
                }
                WebGPU::drawEditorSprites(scenePass, std::move(data), std::move(counts), std::move(images),
                                          !ignoreDepth && !_screenOnly);
                return;
            }
#endif
            GLboolean previousDepthMask = GL_TRUE;
            const bool previousDepthTest = glIsEnabled(GL_DEPTH_TEST);
            if (ignoreDepth)
            {
                glGetBooleanv(GL_DEPTH_WRITEMASK, &previousDepthMask);
                glDisable(GL_DEPTH_TEST);
                glDepthMask(GL_FALSE);
            }
            SpriteRenderBatch(_useCameraProjection, _projectionOverride);
            if (ignoreDepth)
            {
                glDepthMask(previousDepthMask);
                if (previousDepthTest) glEnable(GL_DEPTH_TEST);
            }
        };

        Matrix4 centeredCameraProjection = glm::ortho(-halfWidth, halfWidth, -halfHeight, halfHeight, -100.0f, 100.0f);

        const Matrix4* cameraProjectionOverride = nullptr;
        bool useCameraProjection = true;

        if (editorCameraOverride)
        {
            cameraProjectionOverride = &overrideProjection;
            useCameraProjection = false;
        }
        else if (!cameraFound)
        {
            cameraProjectionOverride = &centeredCameraProjection;
            useCameraProjection = false;
        }

        if (renderWorldSpaceUi)
        {
            Matrix4 worldProjection = Matrix4(1.0f);
            bool hasWorldProjection = false;
            if (vrCamera)
            {
                worldProjection = scene->GetVRCamera().projection * scene->GetVRCamera().view;
                hasWorldProjection = true;
            }
            else if (scene->HasEditorCamera3DOverride())
            {
                worldProjection =
                    scene->GetEditorCamera3DProjection() *
                    scene->GetEditorCamera3DView();
                hasWorldProjection = true;
            }
            else if (scene->HasLastRenderCamera())
            {
                worldProjection =
                    scene->GetLastRenderProjection() *
                    scene->GetLastRenderView();
                hasWorldProjection = true;
            }

            if (hasWorldProjection)
            {
                renderPass(Canis::CanvasRenderMode::WORLD_SPACE, &worldProjection, false);
                bool hasWorldOverlay = false;
                for (auto handle : _registry.view<Canvas>())
                {
                    const auto& canvas = _registry.get<Canvas>(handle);
                    hasWorldOverlay |= canvas.active && canvas.renderMode == CanvasRenderMode::WORLD_SPACE && !canvas.depthTest;
                }
                if (hasWorldOverlay)
                    renderPass(Canis::CanvasRenderMode::WORLD_SPACE, &worldProjection, false, false);
            }
        }

        // World-space UI uses scene depth; overlays paint afterward without touching it.
        if (renderScreenSpaceUi)
        {
            GLint previousViewport[4];
            if (fittedCamera && !native)
            {
                glGetIntegerv(GL_VIEWPORT, previousViewport);
                const auto box = camera2D->GetPixelViewport(previousViewport[2], previousViewport[3]);
                glViewport(previousViewport[0] + box.x, previousViewport[1] + box.y, box.z, box.w);
            }
            renderPass(Canis::CanvasRenderMode::SCREEN_SPACE_CAMERA, cameraProjectionOverride, useCameraProjection);
            if (combined)
                renderPass(Canis::CanvasRenderMode::SCREEN_SPACE_CAMERA, cameraProjectionOverride, useCameraProjection, false, true);
            if (fittedCamera && !native)
                glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
            if (!_worldOnly)
                renderPass(Canis::CanvasRenderMode::SCREEN_SPACE_OVERLAY,
                           editorCameraOverride ? &overrideProjection : &centeredCameraProjection, false);
        }

        if (!native)
        {
            glDisable(GL_DEPTH_TEST);
            glDisable(GL_BLEND);
        }
    }
} // end of Canis namespace
