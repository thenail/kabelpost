// Serves the built pages from dist/, with headers a privacy page should
// practise as well as preach: no third-party anything, no referrer leaks.
export default {
  async fetch(request, env) {
    const response = await env.ASSETS.fetch(request);
    const headers = new Headers(response.headers);
    headers.set("Content-Security-Policy",
      "default-src 'none'; style-src 'self'; font-src 'self'; img-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'");
    headers.set("Referrer-Policy", "no-referrer");
    headers.set("X-Content-Type-Options", "nosniff");
    headers.set("Permissions-Policy", "interest-cohort=()");
    return new Response(response.body, { status: response.status, statusText: response.statusText, headers });
  },
};
