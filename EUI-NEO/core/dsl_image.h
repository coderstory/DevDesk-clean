#pragma once

// 图片家族头：ImageBuilder / SvgBuilder + Ui::image/svg 工厂定义。
// 家族头之间禁止互相 include（隔离前提）。

#include "core/dsl_builder_base.h"
#include "core/dsl_core.h"
#include "core/dsl_ui.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

namespace core::dsl {

/** @brief 图片图元构建器；可选择普通来源、动态像素流或外部 GPU 图像。 */
class ImageBuilder : public BuilderBase<ImageBuilder> {
public:
    /** @brief 借用 Ui 并保存稳定 id；构建器不拥有 Ui，二者仅在当前组合阶段使用。 */
    ImageBuilder(Ui& ui, Element* element) : BuilderBase<ImageBuilder>(ui, element) {}

    /** @brief 指定图片或 SVG 来源；支持情况由图元类型决定。 */
    ImageBuilder& source(const std::string& value) {
        // 继承的链式 setter 返回 ImageBuilder&，源语义必须由元素类型决定。
        if (element_->kind == ElementKind::Svg) {
            element_->svgSource = value;
            element_->imageSource.clear();
        } else {
            element_->imageSource = value;
            element_->svgSource.clear();
        }
        element_->imageStream.reset();
        element_->gpuImage.reset();
        return *this;
    }

    /** @brief 绑定共享图像流；覆盖普通文件来源。 */
    ImageBuilder& stream(const std::shared_ptr<core::render::ImageStream>& value) {
        element_->gpuImage.reset();
        element_->imageStream = value;
        element_->imageSource.clear();
        element_->svgSource.clear();
        return *this;
    }

    /** @brief 绑定外部 GPU 图像；原纹理内容变化后递增 revision 并请求 UI 更新。 */
    ImageBuilder& texture(const std::shared_ptr<const core::render::GpuImage>& value,
                          std::uint64_t revision = 0) {
        element_->gpuImage = value;
        element_->gpuImageRevision = revision;
        element_->imageStream.reset();
        element_->imageSource.clear();
        element_->svgSource.clear();
        return *this;
    }

    /** @brief 使用 Bing 每日图片接口生成远程图片来源。 */
    ImageBuilder& bingDaily(int idx = 0, const std::string& mkt = "zh-CN") {
        return source("bing://daily?idx=" + std::to_string(std::max(0, idx)) + "&mkt=" + mkt);
    }

    /** @brief 设置与图像像素相乘的 RGBA 调色值。 */
    ImageBuilder& tint(const Color& value) {
        element_->color = value;
        return *this;
    }

    /** @brief 设置圆角的逻辑半径。 */
    ImageBuilder& radius(float value) {
        element_->radius = std::max(0.0f, value);
        return *this;
    }

    /** @brief 设置不透明度；0 为透明，1 为完全不透明。 */
    ImageBuilder& opacity(float value) {
        element_->opacity = std::clamp(value, 0.0f, 1.0f);
        return *this;
    }

    /** @brief 设置模糊半径；使用逻辑单位。 */
    ImageBuilder& blur(float value) {
        element_->blur = std::max(0.0f, value);
        return *this;
    }

    /** @brief 切换图像纹理的纵向翻转。 */
    ImageBuilder& flipVertically(bool value = true) {
        element_->imageFlipVertically = value;
        return *this;
    }

    /** @brief 选择图像在布局框内的缩放与裁剪策略。 */
    ImageBuilder& fit(ImageFit value) {
        element_->imageFit = value;
        return *this;
    }

    /** @brief 保持图片纵横比铺满区域，超出部分裁剪。 */
    ImageBuilder& cover() {
        return fit(ImageFit::Cover);
    }

    /** @brief 保持图片纵横比完整显示，剩余空间留空。 */
    ImageBuilder& contain() {
        return fit(ImageFit::Contain);
    }

    /** @brief 把图像拉伸到布局宽高，不保持纵横比。 */
    ImageBuilder& stretch() {
        return fit(ImageFit::Stretch);
    }

    /** @brief 指定 cover 裁剪所使用的逻辑视口尺寸与偏移。 */
    ImageBuilder& coverViewport(float canvasWidth, float canvasHeight, float offsetX = 0.0f, float offsetY = 0.0f) {
        element_->imageHasCoverViewport = true;
        element_->imageCoverViewportSize = {std::max(0.0f, canvasWidth), std::max(0.0f, canvasHeight)};
        element_->imageCoverViewportOffset = {std::max(0.0f, offsetX), std::max(0.0f, offsetY)};
        return *this;
    }

    /** @brief 设置视觉平移，不改变父布局分配的空间。 */
    ImageBuilder& translate(float xValue, float yValue) {
        element_->transform.translate = {xValue, yValue};
        return *this;
    }

    /** @brief 设置三维视觉平移，不改变布局尺寸。 */
    ImageBuilder& translate3d(float xValue, float yValue, float zValue) {
        element_->transform.translate = {xValue, yValue};
        element_->transform.translateZ = zValue;
        return *this;
    }

    /** @brief 设置横向视觉平移，不重新排列兄弟节点。 */
    ImageBuilder& translateX(float value) {
        element_->transform.translate.x = value;
        return *this;
    }

    /** @brief 设置纵向视觉平移，不重新排列兄弟节点。 */
    ImageBuilder& translateY(float value) {
        element_->transform.translate.y = value;
        return *this;
    }

    /** @brief 设置深度方向视觉平移；配合透视变换使用。 */
    ImageBuilder& translateZ(float value) {
        element_->transform.translateZ = value;
        return *this;
    }

    /** @brief 设置缩放系数；1 表示原尺寸。 */
    ImageBuilder& scale(float value) {
        element_->transform.scale = {value, value};
        return *this;
    }

    /** @brief 设置缩放系数；1 表示原尺寸。 */
    ImageBuilder& scale(float xValue, float yValue) {
        element_->transform.scale = {xValue, yValue};
        return *this;
    }

    /** @brief 设置平面视觉旋转，角度使用弧度。 */
    ImageBuilder& rotate(float radians) {
        element_->transform.rotate = radians;
        return *this;
    }

    /** @brief 设置绕 X 轴的视觉旋转，使用弧度。 */
    ImageBuilder& rotateX(float radians) {
        element_->transform.rotateX = radians;
        return *this;
    }

    /** @brief 设置绕 Y 轴的视觉旋转，使用弧度。 */
    ImageBuilder& rotateY(float radians) {
        element_->transform.rotateY = radians;
        return *this;
    }

    /** @brief 设置绕 Z 轴的视觉旋转，使用弧度。 */
    ImageBuilder& rotateZ(float radians) {
        element_->transform.rotate = radians;
        return *this;
    }

    /** @brief 设置透视距离，配合三维视觉变换使用。 */
    ImageBuilder& perspective(float value) {
        element_->transform.perspective = std::max(0.0f, value);
        return *this;
    }

    /** @brief 设置变换原点相对布局框的比例坐标。 */
    ImageBuilder& transformOrigin(float xValue, float yValue) {
        element_->transform.origin = {xValue, yValue};
        return *this;
    }
};

/** @brief SVG 图元构建器；解析后的图像复用图片布局与交互属性。 */
class SvgBuilder : public ImageBuilder {
public:
    /** @brief 借用 Ui 并保存稳定 id；构建器不拥有 Ui，二者仅在当前组合阶段使用。 */
    SvgBuilder(Ui& ui, Element* element) : ImageBuilder(ui, element) {}

    /** @brief 指定图片或 SVG 来源；支持情况由图元类型决定。 */
    SvgBuilder& source(std::string value) {
        ImageBuilder::source(value);
        return *this;
    }

};

inline ImageBuilder Ui::image(const std::string& id) {
    return ImageBuilder(*this, addElement(ElementKind::Image, id));
}

inline SvgBuilder Ui::svg(const std::string& id) {
    return SvgBuilder(*this, addElement(ElementKind::Svg, id));
}

} // namespace core::dsl
