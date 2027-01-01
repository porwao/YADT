// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/look.hpp"
#include "page_content.hpp"
#include "touch.hpp"

#include <thread>

namespace yadt::ui {

/// Shows pictures as large as the page, one after the other, to zoom in and to move around in them.
class PictureView : public brls::View, public Content, public Touchable {
public:
    /// What `look` has, beginning with the texture `first`. At its end it goes on with the next file of the
    /// same kind, if the place has any.
    PictureView(ContentPage& page, std::shared_ptr<const Look> look, std::size_t first, Place place);
    ~PictureView() override;
    bool stopped() override;
    void touched(Point at, Point moved, float zoom) override;
    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
    void layout(NVGcontext* vg, brls::Style* style, brls::FontStash* stash) override;

private:
    /// One of the pictures. `item` counts the layers of all textures of its file; `Last` is the last one.
    struct Target {
        static constexpr std::size_t Last = ~std::size_t(0);
        std::size_t file = 0, item = 0;
        bool operator==(const Target& other) const { return file == other.file && item == other.item; }
    };
    /// What the thread hands over.
    struct Loaded {
        Target target;
        std::shared_ptr<const Look> look; ///< Null if the file could not be opened.
        Picture picture;                  ///< Perhaps smaller than the real one,
        u32 width = 0, height = 0;        ///< which has this size.
        bool invisible = false;           ///< It is transparent everywhere.
        std::string error;
    };
    enum class Show { All, Opaque, Red, Green, Blue, Alpha };

    static std::size_t itemsOf(const Look& look);
    /// The texture and the layer behind an item.
    static std::pair<std::size_t, u32> placeOf(const Look& look, std::size_t item);
    static void load(Loaded& result, const Place& place, const Job& job);

    void start();
    void finish(NVGcontext* vg);
    void step(bool forward);
    bool nextTo(Target& target, bool forward) const;
    void save();
    void fit();
    void zoomBy(float factor, Point at);
    void moveBy(float x, float y);
    void readSticks();
    void limit();
    void tell();
    void drawPicture(NVGcontext* vg, brls::FrameContext* ctx);
    float wholeScale() const;

    ContentPage& page_;
    const Place place_;
    Target wanted_;
    std::thread thread_;
    Job job_;
    Loaded loading_; ///< Of the thread, until `ready_`.
    std::atomic<bool> ready_ { true };
    bool closing_ = false;
    double started_ = 0;

    Loaded shown_; ///< Its pixels are in `image_`.
    bool any_ = false;
    int image_ = 0, board_ = 0;
    Show show_ = Show::All;
    bool forced_ = false;                 ///< Not by somebody's choice, and for this one picture only.
    bool sharp_ = false, changed_ = true; ///< How the graphics chip reads the image, and whether that has to be told.
    bool whole_ = true;                   ///< It shows as large as it fits.
    float scale_ = 1;                     ///< Units of the interface per pixel.
    Point middle_;                        ///< The place in the picture that is in the middle of the page.
    double lastRound_ = 0;
    std::string told_;
};

} // namespace yadt::ui
