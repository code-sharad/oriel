// A browser keeps https:// links to itself, so a page's WhatsApp community or
// chat button opens a tab instead of Oriel. Oriel owns whatsapp://, so turn
// the WhatsApp links this page clicks into that scheme; the desktop handler
// then brings Oriel forward with the same chat, invite, or message.
//
// Only plain clicks on links are touched. Ctrl-click, middle-click, and any
// other link on the page are left alone.

(() => {
  const inviteCode = /^[A-Za-z0-9_-]{1,64}$/;
  const phoneNumber = /^[0-9+]{1,20}$/;

  function orielUrl(url) {
    if (url.protocol !== 'https:' && url.protocol !== 'http:') return '';
    const host = url.hostname.toLowerCase();

    // A group or community invite code.
    if (host === 'chat.whatsapp.com') {
      const code = url.pathname.split('/').filter(Boolean)[0];
      return code && inviteCode.test(code) ? 'whatsapp://chat?code=' + encodeURIComponent(code) : '';
    }

    // wa.me/<number>[?text=…]. Other wa.me paths (message short links) are
    // not phone numbers, so leave them for the browser instead of guessing.
    if (host === 'wa.me') {
      const number = url.pathname.split('/').filter(Boolean)[0];
      if (!number || !phoneNumber.test(number)) return '';
      return 'whatsapp://send?phone=' + encodeURIComponent(number)
             + (url.search ? '&' + url.search.slice(1) : '');
    }

    // The long form of the same message link.
    if (host === 'api.whatsapp.com' && (url.pathname === '/send' || url.pathname === '/send/'))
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
