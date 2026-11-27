// Copy this file to dashboard/config.js and fill in your own values.
// config.js is git-ignored, same pattern as include/secrets.h.
//
// The publishable key is meant to live in a browser: Row Level Security is what protects
// the data (anyone may SELECT readings, only the gateway user may INSERT).
// Never put the service_role / secret key here.
window.AQUAFISH_CONFIG = {
  supabaseUrl: 'https://your-project-ref.supabase.co',   // no trailing slash
  supabaseKey: 'sb_publishable_xxxxxxxxxxxxxxxx',
  nodeId: 'node1',   // show this node only; '' = newest rows from any node
};
