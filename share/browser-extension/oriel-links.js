// A browser keeps https:// links to itself, so a page's WhatsApp community or
// chat button opens a tab instead of Oriel. Oriel owns whatsapp://, so turn
// the WhatsApp links this page clicks into that scheme; the desktop handler
// then brings Oriel forward with the same chat, invite, or message.
//
// Only plain clicks on links are touched. Ctrl-click, middle-click, and any
// other link on the page are left alone.

(() => {
  function orielUrl(url) {
    const host = url.hostname.toLowerCase();

    // A group or community invite code.
    if (host === 'chat.whatsapp.com') {
      const code = url.pathname.split('/').filter(Boolean)[0];
      return code ? 'whatsapp://chat?code=' + encodeURIComponent(code) : '';
    }

    // wa.me/<number>[?text=…]
    if (host === 'wa.me') {
      const number = url.pathname.split('/').filter(Boolean)[0];
      if (!number) return '';
      return 'whatsapp://send?phone=' + encodeURIComponent(number)
             + (url.search ? '&' + url.search.slice(1) : '');
    }

    // The long form of the same message link.
    if (host === 'api.whatsapp.com' && url.pathname === '/send')
      return 'whatsapp://send' + (url.search || '');

    // WhatsApp Web's own invite page, linked directly by some sites.
    if (host === 'web.whatsapp.com' && url.pathname === '/accept')
      return 'whatsapp://chat' + (url.search || '');

    return '';
  }

  document.addEventListener('click', (event) => {
    if (event.defaultPrevented || event.button !== 0
        || event.ctrlKey || event.metaKey || event.shiftKey || event.altKey)
      return;

    const link = event.target instanceof Element ? event.target.closest('a[href]') : null;
    if (!link)
      return;

    let target;
    try {
      target = new URL(link.href);
    } catch {
      return;
    }

    const oriel = orielUrl(target);
    if (!oriel)
      return;

    event.preventDefault();
    event.stopPropagation();
    window.location.href = oriel;
  }, true);
})();
