#pragma once
// Color schemes (Settings > Interface > Colors): one color mapping for the whole interface. It is
// applied to every color of the stylesheet (citrux.rcss, swapped in at once) and to every color the
// nanovg views draw (theme::rgb), so all windows follow without each knowing about schemes.
//   The stylesheet's own colors are only the source every scheme maps from; Hornet (the
//   default) is listed last below. High contrast: black, white and pure bright accents.
//   Monokai / Dracula: greys follow the palette's background-to-foreground ramp by lightness,
//   accents become the palette's nearest accent hue (dark and light variants kept).
//   M2000: a deep navy-blue ramp up to brushed silver, teal / green / lime blocks, orange icons.
//   Cactus: deep teal to treasury green greys, soft green / soft teal highlights.
//   Nightwatch: blood-dark maroon to signal red, pink-white text, orange / gold / green / blue accents.
//   Buzz: bee-stripe brown-black to honey amber and wax cream, warm honey / orange accents.
//   Gray Alien: a light scheme (Ableton-like greys): the dark greys become light greys, light text
//   becomes near black (the ramp folds over), accents orange / yellow / green / teal / blue, their
//   light variants darkened to stay readable on grey.
//   High contrast light: black and white only (greys between): white fields and panels, black
//   text, borders, readouts and lit buttons; colors become greys by how strong they were.
//   Fruity: blue-slate panels and grids, light grey text, lime green LEDs and lit buttons, orange
//   highlights, red / blue / teal for the rest; dark slate screens with light readouts.
//   Skale: the stylesheet's own colors, unchanged (dark blue-grey, green readouts, light blue).
//   Hornet: black and charcoal panels, signal yellow accents (amber, a red-orange for warnings),
//   warm off-white text, yellow readouts on black screens, deep mustard title bars.
#include <cstdint>
#include <string>
#include <vector>

namespace Rml { class ElementDocument; }

namespace daw {

enum ColorSchemeId { kSchemeHornet, kSchemeHighContrast, kSchemeMonokai, kSchemeDracula, kSchemeM2000, kSchemeCactus, kSchemeNightwatch, kSchemeBuzz, kSchemeGrayAlien, kSchemeHighContrastLight, kSchemeFruity, kSchemeSkale, kSchemeCount };

const std::vector<const char*>& ColorSchemeNames(); // "Hornet", "High contrast", "Monokai", "Dracula", "M2000", "Cactus", "Nightwatch", "Buzz", "Gray Alien", "High contrast light", "Fruity", "Skale"
int ColorScheme();
int ColorSchemeRevision();       // changes with the scheme: views redraw
void SetColorScheme(int scheme); // the drawn views (call ApplyColorScheme for the stylesheet)
// the stylesheet in this scheme, into the document (reads assets/ui/citrux.rcss)
bool ApplyColorScheme(Rml::ElementDocument* doc, const std::string& root);

// the scheme's color for r, g, b (0..255)
void MapColor(int& r, int& g, int& b);

} // namespace daw
