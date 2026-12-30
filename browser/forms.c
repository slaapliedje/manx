/*
 * forms.c - a form's fields used: text typed, boxes ticked, lists chosen
 * from, the form sent.
 */
#include "internal.h"


/* :checked, asked by the style sheet: the field's state (an <option>:
 * its <select>'s choice) */
int br_h_checked(void *ctx, nodeid node)
{
	const struct field *f;
	nodeid sel;

	(void)ctx;
	if (!g_have_forms)
		return 0;
	if (DOC_NODE(&g_doc, node)->tag == TAG_OPTION) {
		for (sel = DOC_NODE(&g_doc, node)->parent;
			sel && DOC_NODE(&g_doc, sel)->tag != TAG_SELECT;
			sel = DOC_NODE(&g_doc, sel)->parent)
			;
		f = sel ? forms_field(&g_forms, sel) : NULL;
		return f != NULL && f->selected == node;
	}
	f = forms_field(&g_forms, node);
	return f != NULL && (f->type == FT_CHECKBOX || f->type == FT_RADIO) && f->checked;
}


/* a field's state changed: rules with :checked may say otherwise now */
void br_field_changed(void)
{
	if (g_doc.sheet && css_has_checked(g_doc.sheet))
		css_touch(g_doc.sheet);
}


void br_choose_option(struct field *f)
{
	static nodeid opts[FORMS_MAX_OPTIONS];
	static char *items[FORMS_MAX_OPTIONS];
	int n = forms_options(&g_forms, f, opts, FORMS_MAX_OPTIONS), i, cur = 0, pick;

	if (n == 0) {
		br_message("The list is empty.", NULL);
		return;
	}
	for (i = 0; i < n; i++) {
		struct field tmp = *f;

		tmp.selected = opts[i];
		if ((items[i] = xstrdup(forms_text(&g_forms, &tmp))) == NULL) {
			n = i;			/* (no memory: the ones so far) */
			break;
		}
		if (opts[i] == f->selected)
			cur = i;
	}
	if (n == 0)
		return;
	pick = br_menu("Choose:", items, n, cur);
	for (i = 0; i < n; i++)
		xfree(items[i]);
	if (pick >= 0) {
		nodeid at = f->node;

		forms_choose(f, opts[pick]);
		br_relayout_keep();
		br_js_event(at, "input", NULL);
		br_js_event(at, "change", NULL);
	}
}


/* does the form hold a password someone typed? */
int br_has_password(nodeid form)
{
	int i;

	for (i = 0; i < g_forms.n; i++)
		if (g_forms.f[i].form == form && g_forms.f[i].type == FT_PASSWORD
			&& g_forms.f[i].value && g_forms.f[i].value[0])
			return 1;
	return 0;
}


void br_submit_now(nodeid form, nodeid submitter);

void br_submit(nodeid form, nodeid submitter)
{
	if (form && br_js_event(form, "submit", NULL))
		return;
	br_submit_now(form, submitter);
}


void br_submit_now(nodeid form, nodeid submitter)
{
	struct submission sub;
	const char *why = "";

	if (forms_submit(&g_forms, form, submitter, &g_base,
		g_load.cs, &sub, &why) < 0) {
		br_message("Can't send the form: %s.", why);
		return;
	}
	if (strncmp(sub.url, "http:", 5) == 0 && br_has_password(form)
		&& !br_confirm("This sends a password unencrypted (http). Send it? "
		"(y/n) ")) {
		xfree(sub.body);
		return;
	}
	if (strcmp(sub.method, "POST") == 0)
		br_visit_post(sub.url, sub.body, sub.body_len, sub.type);
	else
		br_visit(sub.url);
}


/* Enter in a text field: the next one, or send the form (as browsers
 * do: with its first button, or alone when it's the only field) */
void br_after_text(struct field *f)
{
	struct field *next = forms_next_text(&g_forms, f);
	int i, ntext = 0;

	if (next) {
		br_select_link(br_link_of(next->node));
		return;
	}
	if (!f->form)
		return;
	for (i = 0; i < g_forms.n; i++)
		if (g_forms.f[i].form == f->form && (g_forms.f[i].type == FT_SUBMIT
			|| g_forms.f[i].type == FT_IMAGE)) {
			br_submit(f->form, g_forms.f[i].node);
			return;
		}
	for (i = 0; i < g_forms.n; i++)
		if (g_forms.f[i].form == f->form && (g_forms.f[i].type == FT_TEXT
			|| g_forms.f[i].type == FT_PASSWORD))
			ntext++;
	if (ntext == 1)
		br_submit(f->form, 0);
}


void br_edit_text(struct field *f)
{
	char buf[1024], label[64];
	const char *name = doc_attr(&g_doc, f->node, ATTR_PLACEHOLDER);

	if (name == NULL || !*name)
		name = doc_attr(&g_doc, f->node, ATTR_NAME);
	if (name == NULL || !*name)
		name = f->type == FT_PASSWORD ? "Password" : "Text";
	snprintf(label, sizeof label, "%.40s: ", name);
	snprintf(buf, sizeof buf, "%s", f->value ? f->value : "");
	if (!br_prompt(label, buf, sizeof buf,
		f->type == FT_PASSWORD ? BROWSER_PROMPT_MASK : 0))
		return;
	forms_set_text(f, buf);
	br_relayout_keep();
	if (pagejs_running()) {
		nodeid at = f->node;

		br_js_event(at, "input", NULL);
		br_js_event(at, "change", NULL);
		if (br_js_event(at, "keydown", "Enter") || br_js_event(at, "keyup", "Enter")
			|| g_js_go[0] || (f = forms_field(&g_forms, at)) == NULL)
			return;
	}
	br_after_text(f);
}


/* a textarea: in the front end's editor, else as a line of text */
void br_edit_area(struct field *f)
{
	char *text;

	if (CB.edit == NULL || (text = CB.edit(CB.ctx, f->value ? f->value : "")) == NULL) {
		br_edit_text(f);
		return;
	}
	forms_set_text(f, text);
	xfree(text);
	br_relayout_keep();
}

void br_field_action(nodeid node)
{
	struct field *f = g_have_forms ? forms_field(&g_forms, node) : NULL;

	if (f == NULL) {
		br_message("That field can't be used.", NULL);
		return;
	}
	if (doc_attr(&g_doc, node, ATTR_DISABLED)) {
		br_message("That field is disabled.", NULL);
		return;
	}
	switch (f->type) {
	case FT_TEXT:
	case FT_PASSWORD:
		if (doc_attr(&g_doc, node, ATTR_READONLY))
			br_message("That field is read-only.", NULL);
		else
			br_edit_text(f);
		break;
	case FT_TEXTAREA:
		br_edit_area(f);
		break;
	case FT_CHECKBOX:
	case FT_RADIO:
		/* (ticked first; a script that says no has it as it was) */
		forms_click(&g_forms, f);
		br_field_changed();
		br_relayout_keep();
		if (br_js_event(node, "click", NULL)) {
			if (f->type == FT_CHECKBOX && (f = forms_field(&g_forms, node)) != NULL) {
				forms_click(&g_forms, f);
				br_field_changed();
				br_relayout_keep();
			}
			break;
		}
		br_js_event(node, "input", NULL);
		br_js_event(node, "change", NULL);
		break;
	case FT_SELECT:
		br_choose_option(f);
		break;
	case FT_SUBMIT:
	case FT_IMAGE:
		if (br_js_event(node, "click", NULL) || (f = forms_field(&g_forms, node)) == NULL
			|| (!f->form && pagejs_running()))
			break;
		br_submit(f->form, f->node);
		break;
	case FT_RESET:
		if (br_js_event(node, "click", NULL) || (f = forms_field(&g_forms, node)) == NULL)
			break;
		forms_reset(&g_forms, f->form);
		br_field_changed();
		br_relayout_keep();
		br_message("The form is back as it was.", NULL);
		break;
	case FT_BUTTON:
		if (pagejs_running())
			br_js_event(node, "click", NULL);
		else
			br_message("That button needs JavaScript.", NULL);
		break;
	case FT_FILE:
		br_message("Manx can't upload files.", NULL);
		break;
	default:
		break;
	}
}
