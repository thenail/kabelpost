#pragma once

#include <string>
#include "Mime/Mime.h"

/// The document the reading pane shows for a message (DESIGN.md section 14):
/// the HTML body - or the plain text, escaped and with links made clickable -
/// wrapped so that nothing in it can reach the network. A Content-Security-
/// Policy allows only images carried in the message itself (data: URIs, to
/// which cid: references are rewritten). Remote images, fonts, frames and
/// forms are all refused; scripts are off in the view as well.
namespace Kabelpost::Core::Render
{
    // No scroll bar style of the page's own: one would make Chromium draw a
    // classic bar in a strip beside the page; the views take Fluent overlay
    // bars instead (Controls/WebEnvironment.h), floating on it as in Edge.

    /// Mail in the dark theme, as Outlook shows it: run by the reading pane
    /// on every page it opens (the page's own scripts are off; this one is
    /// the app's), and only when the view prefers dark - the page waiting
    /// hidden till then (its style), and shown again whatever happens. Every element's
    /// colours as the page ends up with them - its stylesheets, its
    /// attributes, what it inherits - turned around in OKLab, hue kept:
    /// light backgrounds and borders darkened (white to the card's #2b2b2b),
    /// dark text lightened (black to near white). Colours already dark
    /// behind, or light in front, stay; pictures are left as they are; and
    /// mail on a dark backdrop of its own is left whole, made for the dark.
    inline constexpr wchar_t DarkMailScript[] = LR"JS((() => {
  if (!matchMedia('(prefers-color-scheme: dark)').matches) return;
  const show = () => document.body && document.body.style.setProperty('visibility', 'visible', 'important');
  const toLinear = c => { c /= 255; return c <= 0.04045 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4); };
  const toByte = c => Math.round(Math.min(1, Math.max(0, c <= 0.0031308 ? 12.92 * c : 1.055 * Math.pow(c, 1 / 2.4) - 0.055)) * 255);
  const toLab = (r, g, b) => {
    r = toLinear(r); g = toLinear(g); b = toLinear(b);
    const l = Math.cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
    const m = Math.cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
    const s = Math.cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    return [0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
            1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
            0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s];
  };
  const toRgb = (L, a, b) => {
    const l = (L + 0.3963377774 * a + 0.2158037573 * b) ** 3;
    const m = (L - 0.1055613458 * a - 0.0638541728 * b) ** 3;
    const s = (L - 0.0894841775 * a - 1.2914855480 * b) ** 3;
    return [toByte(4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s),
            toByte(-1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s),
            toByte(-0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s)];
  };
  const turn = (value, front) => {
    const found = /rgba?\(([^)]*)\)/.exec(value);
    if (!found) return null;
    const p = found[1].split(/[\s,\/]+/).filter(Boolean).map(Number);
    const alpha = p.length > 3 ? p[3] : 1;
    if (!(alpha > 0)) return null;
    let [L, a, b] = toLab(p[0], p[1], p[2]);
    if (front) {
      if (L >= 0.6) return null;
      L = 0.93 - L * 0.55;
    } else {
      if (L <= 0.5) return null;
      L = 0.29 + (1 - L) * 0.42;
      a *= 0.85; b *= 0.85;
    }
    const [R, G, B] = toRgb(L, a, b);
    return 'rgba(' + R + ',' + G + ',' + B + ',' + alpha + ')';
  };
  const lightness = value => {
    const found = /rgba?\(([^)]*)\)/.exec(value);
    if (!found) return 1;
    const p = found[1].split(/[\s,\/]+/).filter(Boolean).map(Number);
    return toLab(p[0], p[1], p[2])[0];
  };
  const run = () => { try { turnAll(); } finally { show(); } };
  const turnAll = () => {
    // The page's backdrop: the root's background, or the body's, which a
    // browser paints behind the whole page - white when neither has one.
    const solid = v => v && !/^rgba\([^)]*,\s*0\)$/.test(v) && v !== 'transparent';
    const rootBack = getComputedStyle(document.documentElement).backgroundColor;
    const bodyBack = document.body ? getComputedStyle(document.body).backgroundColor : '';
    const backdrop = solid(rootBack) ? rootBack : solid(bodyBack) ? bodyBack : 'rgb(255, 255, 255)';
    // Mail made dark already - a dark backdrop - is shown as its sender
    // made it: turned, its bright buttons and dark text on them would not be.
    if (lightness(backdrop) <= 0.5) return;
    const changes = [];
    for (const el of [document.documentElement, ...document.querySelectorAll('body, body *')]) {
      if (el.tagName === 'IMG' || el.tagName === 'PICTURE' || el.tagName === 'VIDEO') continue;
      const cs = getComputedStyle(el);
      const set = [];
      const color = turn(cs.color, true);
      if (color) set.push(['color', color]);
      const back = turn(cs.backgroundColor, false);
      if (back) set.push(['background-color', back]);
      for (const side of ['top', 'right', 'bottom', 'left'])
        if (parseFloat(cs.getPropertyValue('border-' + side + '-width')) > 0) {
          const line = turn(cs.getPropertyValue('border-' + side + '-color'), false);
          if (line) set.push(['border-' + side + '-color', line]);
        }
      if (set.length) changes.push([el, set]);
    }
    // All read before any is changed: what a child inherits is turned once.
    for (const [el, set] of changes) for (const [name, value] of set) el.style.setProperty(name, value, 'important');
    // The backdrop turned as any background is - a light one darkened,
    // one already dark (a black newsletter) kept - so the margins round the
    // body are the page's colour and not a frame of another.
    const root = document.documentElement.style;
    root.setProperty('background-color', turn(backdrop, false) || backdrop, 'important');
    root.setProperty('color-scheme', 'dark', 'important');
  };
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', run); else run();
})();)JS";

    /// Mail laid out wider than the pane - a newsletter's fixed 600-700
    /// pixels - made smaller to fit, as Outlook and Gmail do, rather than cut
    /// off at the right: its frame never scrolls sideways, so what does not
    /// fit is lost. Never below 0.3 of its size, past reading - only in a
    /// pane under a third of the mail's width is it cut. Run by the reading
    /// pane once the page is read in, again once its pictures are, and
    /// whenever the pane changes width; what fits is left as it is. Returns,
    /// for the log, the frame's width, the mail's and the zoom - "" when it
    /// fits.
    inline constexpr wchar_t FitWidthScript[] = LR"JS((() => {
  const body = document.body;
  if (!body) return;
  body.style.removeProperty('zoom');
  const room = document.documentElement.clientWidth;
  if (!(room > 0)) return;
  // How far right the mail reaches: the page's scroll width - and any box
  // further out, run over inside a wrapper that hides what runs over it (a
  // newsletter's 640 pixels in an overflow:hidden <div>), which the scroll
  // width never sees. Boxes of no size - hidden preheaders - don't count.
  let reach = document.documentElement.scrollWidth;
  for (const el of body.getElementsByTagName('*')) {
    const box = el.getBoundingClientRect();
    if (box.width > 0 && box.height > 0 && box.right + window.scrollX > reach) reach = box.right + window.scrollX;
  }
  if (reach <= room + 1) return '';
  // How wide the page is, unzoomed: running over, it counts the body's left
  // margin but not its right one.
  const wide = reach + (parseFloat(getComputedStyle(body).marginRight) || 0);
  // The margins shrink with the rest, so one measure does it.
  const zoom = Math.max(0.3, room / wide);
  body.style.setProperty('zoom', String(zoom));
  // What was measured, for the log: numbers only.
  return Math.round(room) + ' ' + Math.round(wide) + ' ' + zoom.toFixed(2);
})())JS";

    /// The overlay scroll bar shown, as a pointer over the page shows it -
    /// for the reading pane while it hasn't the focus, where Chromium leaves
    /// the bar hidden however the pointer moves. A scroll shows it, so the
    /// page is moved a pixel and back at once: nothing is seen to move.
    inline constexpr wchar_t RevealScrollbarScript[] = LR"JS((() => {
  const y = window.scrollY;
  window.scrollTo({ top: y + 1, behavior: 'instant' });
  if (window.scrollY === y) window.scrollTo({ top: y - 1, behavior: 'instant' });
  window.scrollTo({ top: y, behavior: 'instant' });
})())JS";

    /// The mail's frame in the reading page (ReadingPage) made as tall as
    /// the mail, so the page scrolls as one - heading and mail together, as
    /// Gmail's does. Run on the reading page (not the mail's frame) once the
    /// mail is read in and fitted (FitWidthScript), and again whenever that
    /// changes it. The page keeps where it was scrolled to.
    inline constexpr wchar_t FrameHeightScript[] = LR"JS((() => {
  const frame = document.getElementById('kp-mail');
  const mail = frame && frame.contentDocument;
  if (!mail || !mail.scrollingElement) return;
  const y = window.scrollY;
  frame.style.height = '0px';
  frame.style.height = Math.ceil(mail.scrollingElement.scrollHeight) + 'px';
  window.scrollTo(0, y);
})())JS";

    /// What the reading page heads a message with, Gmail's way: the subject
    /// large, then who sent it beside their picture, to whom, and when.
    /// Plain text: ReadingPage escapes it.
    struct Heading
    {
        std::wstring Subject;
        /// The sender's name - their address when they gave none - and
        /// their address beside it (empty when it is the name already).
        std::wstring Name;
        std::wstring Address;
        /// "To: Alex Morgan", as the user's language puts it; may be empty.
        std::wstring To;
        /// When, short (beside the sender) and in full (its tooltip).
        std::wstring Date;
        std::wstring FullDate;
        /// The sender's brand logo as a data: URI (BIMI), when known; their
        /// initial on a colour of their own otherwise.
        std::wstring Logo;
    };

    /// The page the reading pane shows: the heading, then the mail (a page
    /// from ReadingHtml) in a frame of its own - its styles, its margins,
    /// its zoom kept to itself - or, while there is none yet, status in its
    /// place ("Loading..."). remoteImages as the mail's page was made with:
    /// the frame lives under this page's policy too.
    std::wstring ReadingPage(Heading const& heading, std::wstring const& mail, std::wstring const& status,
                             bool remoteImages = false);

    /// A script for the mail (DarkMailScript, FitWidthScript), run from
    /// the reading page on the mail in its frame: the frame's document,
    /// window and style lookups in place of the page's own. WebView2 runs
    /// nothing in a srcdoc frame itself; the page may, the two sharing an
    /// origin. Its answer is the script's; null without a mail.
    std::wstring InMailFrame(std::wstring_view script);

    /// The mail kept fitted (FitWidthScript, FrameHeightScript) as its frame
    /// changes width - the pane narrowed, the page's narrow layout come -
    /// from within the reading page, once the browser has laid it out anew:
    /// a refit asked for from outside on the pane's resize can run before
    /// that and fit the old width. Run on the reading page; once is enough.
    std::wstring WatchWidthScript();

    /// The letter for a sender without a picture: the first letter or
    /// digit of their name, upper case - "?" for none.
    std::wstring Initial(std::wstring_view name);

    /// The colour of a sender's initial: one of a few, always the same for
    /// the same address, white text readable on each.
    std::wstring AvatarColour(std::wstring_view address);

    /// remoteImages: pictures from the internet too (https only), the
    /// tracking pixels among them left out (RemoveTrackers).
    std::wstring ReadingHtml(Mime::Message const& message, bool remoteImages = false);

    /// The page for a message the user has answered: their answer first,
    /// on a quiet panel under heading (escaped here) - its own text, the
    /// quote of this message in it hidden - then the message as page has it
    /// (ReadingHtml). Its pictures as the page's: from the internet when
    /// remoteImages.
    std::wstring WithReply(std::wstring page, Mime::Message const& reply, std::wstring const& heading,
                           bool remoteImages = false);

    /// Whether the message shows pictures from the internet - which the
    /// reading pane holds back until the user says.
    bool HasRemoteImages(Mime::Message const& message);

    /// The pictures that are there only to tell the sender the message was
    /// opened: images 0 or 1 pixel in size, or hidden. Taken out.
    std::wstring RemoveTrackers(std::wstring html);

    /// Plain text as HTML: escaped, links clickable, line breaks kept.
    std::wstring TextToHtml(std::wstring_view text);

    /// The message's own pictures, referred to by cid:, as data: URIs.
    std::wstring InlineImages(Mime::Message const& message, std::wstring html);

    /// Escapes text for HTML content and attributes.
    std::wstring Escape(std::wstring_view text);
}
