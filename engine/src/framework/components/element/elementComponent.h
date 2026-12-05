// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// A UI element: placed in its parent's (or screen's) rectangle by anchors (x/y bottom-left,
// z/w top-right), pivot and margins (left, bottom, right, top); on a split axis the margins set
// the size. While it has a screen it owns its entity's transform (AGENTS.md, UI elements), so a
// screen-space element's world transform is clip space. Drawn by ElementInput.
//
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/eventHandler.h"
#include "core/math/color.h"
#include "core/math/matrix4.h"
#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "core/math/vector4.h"
#include "framework/components/component.h"
#include "framework/components/element/imageElementGeometry.h"
#include "framework/components/element/markup.h"
#include "framework/components/element/textLayout.h"
#include "framework/handlers/fontResource.h"
#include "scene/graphNodeTransformHook.h"

namespace visutwin::canvas
{
    class Material;
    class ScreenComponent;
    class Sprite;
    class Texture;

    /// A group lays out and draws nothing.
    enum class ElementType
    {
        Group,
        Image,
        Text
    };

    enum class ElementHorizontalAlign
    {
        Left,
        Center,
        Right
    };

    /// The fields given to `setup`, applied in a fixed order.
    struct ElementDesc
    {
        std::optional<ElementType> type;
        std::optional<Vector4> anchor;
        std::optional<Vector2> pivot;
        std::optional<Vector4> margin;
        std::optional<float> left;
        std::optional<float> bottom;
        std::optional<float> right;
        std::optional<float> top;
        std::optional<float> width;
        std::optional<float> height;
        std::optional<bool> useInput;
    };

    class ElementComponent : public Component, public GraphNodeTransformHook
    {
    public:
        ElementComponent(IComponentSystem* system, Entity* entity);
        ~ElementComponent() override;

        /// `setup({})`: derives the margins from the entity's position and finds a screen.
        void initializeComponentData() override;
        void cloneFrom(const Component* source) override;

        /// Initializes the element from `desc`.
        void setup(const ElementDesc& desc);

        /// Unique for the process (an address can be reused); layout groups key children on it.
        uint64_t serial() const { return _serial; }

        ElementType type() const { return _type; }
        void setType(ElementType value) { _type = value; textChanged(); }

        // ---- layout --------------------------------------------------------------------

        const Vector4& anchor() const { return _anchor; }
        void setAnchor(const Vector4& value);

        const Vector2& pivot() const { return _pivot; }
        void setPivot(const Vector2& value);

        /// left, bottom, right, top.
        const Vector4& margin() const { return _margin; }
        void setMargin(const Vector4& value);

        float left() const { return _margin.getX(); }
        void setLeft(float value);
        float bottom() const { return _margin.getY(); }
        void setBottom(float value);
        float right() const { return _margin.getZ(); }
        void setRight(float value);
        float top() const { return _margin.getW(); }
        void setTop(float value);

        /// The authored size; ignored on a split axis, where the anchors and margins rule.
        float width() const { return _width; }
        void setWidth(float value);
        float height() const { return _height; }
        void setHeight(float value);

        /// The size the element actually has.
        float calculatedWidth() const { return _calculatedWidth; }
        void setCalculatedWidth(float value) { setCalculatedWidthInternal(value, true); }
        float calculatedHeight() const { return _calculatedHeight; }
        void setCalculatedHeight(float value) { setCalculatedHeightInternal(value, true); }

        /// The screen ENTITY this element is laid out on, or null.
        Entity* screen() const { return _screen; }
        ScreenComponent* screenComponent() const;

        /// Corners relative to the screen (bottom left, bottom right, top right, top left),
        /// in resolution units with y up from the bottom.
        const std::array<Vector3, 4>& screenCorners();
        /// Screen corners with y DOWN from the top: window points for a screen-space screen.
        const std::array<Vector2, 4>& canvasCorners();
        const std::array<Vector3, 4>& worldCorners();

        /// The transform from the element's local space to the screen's model space.
        const Matrix4& modelTransform() const { return _modelTransform; }

        // ---- screen callbacks -----------------------------------------------------------

        void updateScreen(Entity* screen);
        void onScreenResize(const Vector2& resolution);
        void onScreenRemove(ScreenComponent* screen);

        // ---- appearance, read by ElementInput ------------------------------------------

        // The colour, opacity, sprite and sprite frame setters fire `set:<name>` on a change;
        // a button tracks its image's default look through them.
        float opacity() const { return _opacity; }
        void setOpacity(float value);
        const Color& color() const { return _color; }
        void setColor(const Color& value);
        /// The drawn size: under auto fit, the size the fit chose.
        int fontSize() const { return shouldAutoFit() ? _fittedFontSize : _fontSize; }
        /// The size when not auto fitting.
        void setFontSize(const int value) { _fontSize = std::max(value, 1); textChanged(); }
        /// Shrink the font from maxFontSize toward minFontSize until the text fits. Each works
        /// only while the matching autoWidth / autoHeight is off.
        bool autoFitWidth() const { return _autoFitWidth; }
        void setAutoFitWidth(const bool value) { _autoFitWidth = value; textChanged(); }
        bool autoFitHeight() const { return _autoFitHeight; }
        void setAutoFitHeight(const bool value) { _autoFitHeight = value; textChanged(); }
        int minFontSize() const { return _minFontSize; }
        void setMinFontSize(const int value) { _minFontSize = value; textChanged(); }
        int maxFontSize() const { return _maxFontSize; }
        void setMaxFontSize(const int value) { _maxFontSize = value; textChanged(); }
        /// Wrapping stops at this many lines and the rest runs on in the last. Negative: no limit.
        int maxLines() const { return _maxLines; }
        void setMaxLines(const int value) { _maxLines = value < 0 ? -1 : value; textChanged(); }
        bool shouldAutoFitWidth() const { return _autoFitWidth && !_autoWidth; }
        bool shouldAutoFitHeight() const { return _autoFitHeight && !_autoHeight; }
        bool shouldAutoFit() const { return shouldAutoFitWidth() || shouldAutoFitHeight(); }
        /// The layout at the current (fitted) size.
        TextMeasure measureLayout() const;
        const std::string& text() const { return _text; }
        /// Plain text; clears the localization key.
        void setText(const std::string& value) { _i18nKey.clear(); _text = value; textChanged(); }
        /// The text follows the engine's I18n message for this key. Empty for none.
        const std::string& key() const { return _i18nKey; }
        void setKey(const std::string& value);
        FontResource* fontResource() const { return _fontResource; }
        void setFontResource(FontResource* value) { _fontResource = value; textChanged(); }
        ElementHorizontalAlign horizontalAlign() const { return _horizontalAlign; }
        void setHorizontalAlign(const ElementHorizontalAlign value) { _horizontalAlign = value; _textDirty = true; }
        /// 0 bottom, 0.5 centre (the default), 1 top; the block is measured by the glyph bounds.
        float verticalAlign() const { return _verticalAlign; }
        void setVerticalAlign(const float value) { _verticalAlign = std::clamp(value, 0.0f, 1.0f); _textDirty = true; }
        /// Text outline (thickness 0..1). MSDF fonts only.
        const Color& outlineColor() const { return _outlineColor; }
        void setOutlineColor(const Color& value) { _outlineColor = value; styleChanged(); }
        float outlineThickness() const { return _outlineThickness; }
        void setOutlineThickness(const float value) { _outlineThickness = value; styleChanged(); }
        /// Text drop shadow; the offset is 0.005 of the atlas width per unit. MSDF fonts only.
        const Color& shadowColor() const { return _shadowColor; }
        void setShadowColor(const Color& value) { _shadowColor = value; styleChanged(); }
        const Vector2& shadowOffset() const { return _shadowOffset; }
        void setShadowOffset(const Vector2& value) { _shadowOffset = value; styleChanged(); }
        bool wrapLines() const { return _wrapLines; }
        void setWrapLines(const bool value) { _wrapLines = value; textChanged(); }

        /// Multiplies every glyph's advance (1 = the font's own).
        float spacing() const { return _spacing; }
        void setSpacing(const float value) { _spacing = value; textChanged(); }
        /// Extra space between glyphs as a fraction of the font size, like CSS letter-spacing.
        float letterSpacing() const { return _letterSpacing; }
        void setLetterSpacing(const float value) { _letterSpacing = value; textChanged(); }
        /// Unset, the font size. Under auto fit it scales by the fitted size over maxFontSize.
        float lineHeight() const { return _lineHeight.value_or(static_cast<float>(_fontSize)); }
        void setLineHeight(const float value) { _lineHeight = value; textChanged(); }
        /// Wrapped lines stretch to both edges; lines ended by a break and the last line keep
        /// the alignment.
        bool justify() const { return _justify; }
        void setJustify(const bool value)
        {
            if (value != _justify) {
                _justify = value;
                textChanged();
            }
        }
        /// Only the code points in [rangeStart, rangeEnd) are drawn. A new layout resets the
        /// range to the whole text, so `rangeEnd()` right after `setText` is its length.
        int rangeStart() const { return _rangeStart; }
        void setRangeStart(int value);
        int rangeEnd() const { return _rangeEnd; }
        void setRangeEnd(int value);
        /// Bumped whenever the drawn range changes; ElementInput re-applies it.
        uint64_t rangeVersion() const { return _rangeVersion; }
        /// Reads `[color]`, `[outline]` and `[shadow]` tags; an error draws the text as written.
        bool enableMarkup() const { return _enableMarkup; }
        void setEnableMarkup(const bool value) { _enableMarkup = value; textChanged(); }
        /// The element takes the text's size on that axis unless its anchors split it. A text
        /// that wraps must turn autoWidth off first.
        bool autoWidth() const { return _autoWidth; }
        void setAutoWidth(const bool value) { _autoWidth = value; textChanged(); }
        bool autoHeight() const { return _autoHeight; }
        void setAutoHeight(const bool value) { _autoHeight = value; textChanged(); }

        /// The text drawn: markup stripped, a single space for an empty text.
        const std::string& textSymbols() const { return _symbols; }
        /// The drawn text as code points; markupTags() is indexed by these.
        const std::u32string& textCodePoints() const { return _codePoints; }
        const std::vector<std::optional<MarkupTags>>& markupTags() const { return _markupTags; }
        /// The text's own measured size.
        float textWidth() const { return _textWidth; }
        float textHeight() const { return _textHeight; }
        /// The element's width when wrapping applies; unlimited otherwise.
        float textMaxLineWidth() const;
        /// Empty (the default): LAYERID_UI on a screen of either kind, whose manual draw-order
        /// sort keeps coplanar elements in order. DEVIATION: an element on no screen goes to
        /// LAYERID_WORLD, where upstream still says UI.
        const std::vector<int>& layers() const { return _layers; }
        void setLayers(const std::vector<int>& value) { _layers = value; }
        bool useInput() const { return _useInput; }
        void setUseInput(const bool value) { _useInput = value; }

        // ---- image ----------------------------------------------------------------------

        /// Draws an image element's quad instead of its own material; colour, opacity and texture
        /// then belong to the material. Null draws the element's own.
        const std::shared_ptr<Material>& material() const { return _customMaterial; }
        void setMaterial(std::shared_ptr<Material> value)
        {
            _customMaterial = std::move(value);
            ++_imageVersion;
        }
        /// A texture drawn over the element, through `rect`. Setting one clears the sprite.
        /// Borrowed: whoever loaded it must outlive the element.
        Texture* texture() const { return _texture; }
        void setTexture(Texture* value);
        /// A sprite drawn over the element; setting one clears the texture.
        const std::shared_ptr<Sprite>& sprite() const { return _sprite; }
        void setSprite(std::shared_ptr<Sprite> value);
        /// Clamped to the sprite's frames on set, on a new sprite, and by `clampSpriteFrame`.
        int spriteFrame() const { return _spriteFrame; }
        void setSpriteFrame(int value);
        /// Clamps the frame without firing `set:spriteFrame`, for frames changed under the element.
        void clampSpriteFrame();
        /// The part of the texture drawn: x, y (from the bottom), width, height, as
        /// fractions of the texture. Ignored when a sprite is set.
        const Vector4& rect() const { return _rect; }
        void setRect(const Vector4& value) { _rect = value; ++_imageVersion; }
        /// Overrides the sprite's pixels per unit for a sliced sprite (null = the sprite's).
        std::optional<float> pixelsPerUnit() const { return _pixelsPerUnit; }
        void setPixelsPerUnit(const std::optional<float> value) { _pixelsPerUnit = value; ++_imageVersion; }
        /// The image masks its descendants through the stencil (alpha test 1) and is not drawn
        /// itself. Masks nest.
        bool mask() const { return _mask; }
        void setMask(const bool value)
        {
            if (value != _mask) {
                _mask = value;
                ++_imageVersion;
            }
        }
        /// The nearest mask above, set by ElementInput; a hit on this element must also hit it.
        ElementComponent* maskedBy() const { return _maskedBy; }

        /// The drawer's per-element record (ElementInput's visual). Tagged with its owner, so
        /// another drawer reads null; never cloned.
        [[nodiscard]] void* drawRecord(const void* owner) const
        {
            return _drawRecordOwner == owner ? _drawRecord : nullptr;
        }
        void setDrawRecord(const void* owner, void* record)
        {
            _drawRecordOwner = record ? owner : nullptr;
            _drawRecord = record;
        }
        void setMaskedBy(ElementComponent* value)
        {
            _maskedBy = value;
            if (value) {
                value->_wasUsedAsMask = true;
            }
        }

        /// How the image keeps its aspect inside the rectangle.
        ElementFitMode fitMode() const { return _fitMode; }
        void setFitMode(const ElementFitMode value) { _fitMode = value; ++_imageVersion; }
        /// Bumped by every image setter; ElementInput rebuilds the geometry when it moves.
        uint64_t imageVersion() const { return _imageVersion; }

        /// Drawn in place of the image's quad: triangles in the element's local space (origin at
        /// the pivot, y up), their UVs addressing the texture, or the sprite's atlas. The size,
        /// fit mode and rect leave it as given. Empty draws the quad. DEVIATION: upstream's image
        /// `mesh` is a Mesh; here it is the CPU geometry the element's own quad is built as.
        const ImageGeometry& mesh() const { return _mesh; }
        void setMesh(ImageGeometry value)
        {
            _mesh = std::move(value);
            ++_meshVersion;
        }
        /// Bumped by setMesh; a new mesh swaps the geometry and keeps the material.
        uint64_t meshVersion() const { return _meshVersion; }

        /// The screen's priority in the top 8 bits; the screen assigns it depth-first.
        int drawOrder() const { return _drawOrder; }
        void setDrawOrder(int value);
        bool textDirty() const { return _textDirty; }
        void clearTextDirty() { _textDirty = false; }

    protected:
        // GraphNodeTransformHook.
        void syncTransform(GraphNode& node) override;
        void setNodePosition(GraphNode& node, const Vector3& position) override;
        void setNodeLocalPosition(GraphNode& node, const Vector3& position) override;

    private:
        float absLeft() const { return _localAnchor.getX() + _margin.getX(); }
        float absRight() const { return _localAnchor.getZ() - _margin.getZ(); }
        float absTop() const { return _localAnchor.getW() - _margin.getW(); }
        float absBottom() const { return _localAnchor.getY() + _margin.getY(); }
        bool hasSplitAnchorsX() const;
        bool hasSplitAnchorsY() const;
        /// `value` within the sprite's frames; floored at 0 without a sprite or frames.
        int clampedSpriteFrame(int value) const;

        ElementComponent* parentElement() const;
        void calculateLocalAnchors();
        void calculateSize(bool propagateCalculatedWidth, bool propagateCalculatedHeight);
        void setWidthInternal(float w);
        void setHeightInternal(float h);
        void setCalculatedWidthInternal(float value, bool updateMargins);
        void setCalculatedHeightInternal(float value, bool updateMargins);
        void updateMarginsFromPosition();
        void flagChildrenAsDirty();
        void dirtifyAllCorners();
        void onInsert();
        Entity* parseUpToScreen() const;
        void dirtifyLocal();
        /// Syncs the entity's lazy world transform, which marks the corners dirty if it moved.
        void syncEntityTransform();
        void textChanged();
        /// Markup styles fall back to these, so a text with tags rebuilds its per-style parts.
        void styleChanged()
        {
            if (!_markupTags.empty()) {
                _textDirty = true;
            }
        }
        void updateTextLayout();


        static inline uint64_t _nextSerial = 1;
        uint64_t _serial = _nextSerial++;
        ElementType _type = ElementType::Group;

        Vector4 _anchor = Vector4(0.0f, 0.0f, 0.0f, 0.0f);
        Vector4 _localAnchor = Vector4(0.0f, 0.0f, 0.0f, 0.0f);
        Vector2 _pivot = Vector2(0.0f, 0.0f);
        float _width = 32.0f;
        float _height = 32.0f;
        float _calculatedWidth = 32.0f;
        float _calculatedHeight = 32.0f;
        Vector4 _margin = Vector4(0.0f, 0.0f, -32.0f, -32.0f);

        Matrix4 _modelTransform = Matrix4::identity();
        Matrix4 _screenToWorld = Matrix4::identity();
        Matrix4 _anchorTransform = Matrix4::identity();
        Matrix4 _parentWorldTransform = Matrix4::identity();
        Matrix4 _screenTransform = Matrix4::identity();
        bool _anchorDirty = true;
        bool _sizeDirty = false;

        std::array<Vector3, 4> _screenCorners{};
        std::array<Vector2, 4> _canvasCorners{};
        std::array<Vector3, 4> _worldCorners{};
        bool _cornersDirty = true;
        bool _canvasCornersDirty = true;
        bool _worldCornersDirty = true;

        Entity* _screen = nullptr;
        EventHandlePtr _onInsertHandle;
        // Subscribed on the first key set: a component added to a live entity gets no onEnable.
        void subscribeLocalization();
        void resetLocalizedText();
        std::string _i18nKey;
        EventHandlePtr _localeHandle;
        EventHandlePtr _localeDataAddHandle;
        EventHandlePtr _localeDataRemoveHandle;

        float _opacity = 1.0f;
        Color _color = Color(1.0f, 1.0f, 1.0f, 1.0f);
        int _fontSize = 32;
        std::string _text;
        FontResource* _fontResource = nullptr;
        ElementHorizontalAlign _horizontalAlign = ElementHorizontalAlign::Center;
        bool _wrapLines = false;
        float _verticalAlign = 0.5f;
        std::optional<float> _lineHeight;
        int _fittedFontSize = 32;
        int _minFontSize = 8;
        int _maxFontSize = 32;
        bool _autoFitWidth = false;
        bool _autoFitHeight = false;
        int _maxLines = -1;
        float _spacing = 1.0f;
        float _letterSpacing = 0.0f;
        bool _enableMarkup = false;
        bool _justify = false;
        int _rangeStart = 0;
        int _rangeEnd = 0;
        uint64_t _rangeVersion = 1;
        bool _autoWidth = true;
        bool _autoHeight = true;
        std::string _symbols;
        std::u32string _codePoints;
        std::vector<std::optional<MarkupTags>> _markupTags;
        float _textWidth = 0.0f;
        float _textHeight = 0.0f;
        bool _inTextLayout = false;
        Color _outlineColor = Color(0.0f, 0.0f, 0.0f, 1.0f);
        float _outlineThickness = 0.0f;
        Color _shadowColor = Color(0.0f, 0.0f, 0.0f, 1.0f);
        Vector2 _shadowOffset = Vector2(0.0f, 0.0f);
        bool _textDirty = true;
        bool _useInput = false;
        std::vector<int> _layers;

        Texture* _texture = nullptr;
        std::shared_ptr<Sprite> _sprite;
        int _spriteFrame = 0;
        Vector4 _rect = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
        std::optional<float> _pixelsPerUnit;
        ElementFitMode _fitMode = ElementFitMode::Stretch;
        uint64_t _imageVersion = 1;
        ImageGeometry _mesh;
        uint64_t _meshVersion = 1;
        bool _mask = false;
        std::shared_ptr<Material> _customMaterial;
        ElementComponent* _maskedBy = nullptr;
        const void* _drawRecordOwner = nullptr;
        void* _drawRecord = nullptr;
        // The destructor then clears the elements' _maskedBy pointing here.
        bool _wasUsedAsMask = false;
        int _drawOrder = 0;
    };
}
