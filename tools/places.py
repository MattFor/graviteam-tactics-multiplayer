"""What the names in src/places.h mean, for gtmap of the modkit. The names here are those of its engine.py."""

PREFIX = {
	"opgame_": "i_opgame",
	"mission_": "mission",
	"pack_": "pack",
	"controls_vt_": "vt:i_controls",
	"controls_": "i_controls",
	"page_": "page",
	"line_": "line",
	"formation_vt_": "vt:i_formation",
	"placer_vt_": "vt:i_aiplacer",
	"divisions_vt_": "vt:i_divisions",
	"squad_": "squad",
	"timer_vt_": "vt:i_ctrltimer",
	"timer_": "i_ctrltimer",
	"trigman_": "i_trigman",
	"window_": "i_window",
	"shellphys_vt_": "vt:i_shellphys",
	"round_": "round",
}
SIZES = {"mission_size": "mission", "page_size": "page", "line_size": "line"}
POINTEE = {
	("i_opgame", "opgame_missions"): "mission",
	("mission", "mission_pack"): "pack",
	("i_controls", "controls_pages"): "page",
	("page", "page_lines"): "line",
	("round", "round_shooter"): "unit",
	("round", "round_target"): "unit",
	("round", "round_weapon"): "weapon_def",
}
RETURNS = {"divisions_vt_squad": "squad"}
PARAMS = {
	"find_in_pack": {0: "pack"},
	"unpack": {0: "pack"},
	"unpack_free": {0: "pack"},
	"begin_battle": {0: "i_opgame"},
	"human_wound": {0: "i_human"},
	"shellphys_vt_spawn": {1: "round"},
}
ADDRESS = {
	"find_in_pack": "adv_opgame",
	"unpack": "adv_opgame",
	"unpack_free": "adv_opgame",
	"begin_battle": "adv_opgame",
	"pause_key": "adv_interf",
	"pause_key2": "adv_interf",
	"human_wound": "adv_physic",
}
