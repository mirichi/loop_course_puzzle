#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <math.h>
#include <time.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#else
#define EMSCRIPTEN_KEEPALIVE
#endif

#define MAX_ROWS 50
#define MAX_COLS 50
#define MAX_CELLS 2500
#define MAX_EDGES 5500
#define MAX_DOTS 2700

// Difficulty Levels
#define DIFF_BASIC     1
#define DIFF_EASY      2
#define DIFF_MEDIUM    3
#define DIFF_HARD      4
#define DIFF_GLOBAL_1  5
#define DIFF_GLOBAL_2  6
#define DIFF_GLOBAL_3  7
#define DIFF_EXTREME   8
#define DIFF_GLOBAL_4  9
#define DIFF_LOOKAHEAD 10

// Grid parameters
int rows = 0;
int cols = 0;
int numH = 0;
int numV = 0;
int numEdges = 0;
int numDots = 0;

// Core game buffers
int8_t edgeStates[MAX_EDGES]; // 0 = empty, 1 = line, -1 = cross
int8_t clues[MAX_CELLS];       // 0-3 cell clues, or -1 for null/empty

// Debug globals
static int8_t debug_solved_states[MAX_EDGES];
static bool debug_compare_solved = false;
static const char* dbgSource = "init";
static int lookaheadConfirmedCount = 0;
static int lookaheadMaxLimit = 0;
static int simLookaheadMaxLimit = 0;
static bool isDoingLookahead = false;
static int dbgCell = -1;
static int dbgDot = -1;
static int8_t dbgTargetEdges[MAX_EDGES];
static bool hasDbgTarget = false;

// Generator variables
static int8_t genCells[MAX_ROWS][MAX_COLS];

// Feature Toggles for Benchmarking
bool restrictLogicToLocal = false;
bool enableGF2 = true;
bool enableSimLookahead = true;
bool enforceTokiaji = true;
int solver_cp_max_hop_cap = 255;       // Easy/Medium/Pure: 2 (Hop 1-2 only), Hard/Master: 255
bool solver_eq_adjacent_only = false;  // Easy/Medium/Pure: true (adjacent 2 cells only), Hard/Master: false

// Performance Tracking
double perf_static = 0;
double perf_lut = 0;
double perf_ac3 = 0;
double perf_gf2 = 0;
double perf_lookahead = 0;

EMSCRIPTEN_KEEPALIVE double get_perf_static() { return perf_static; }
EMSCRIPTEN_KEEPALIVE double get_perf_lut() { return perf_lut; }
EMSCRIPTEN_KEEPALIVE double get_perf_ac3() { return perf_ac3; }
EMSCRIPTEN_KEEPALIVE double get_perf_gf2() { return perf_gf2; }
EMSCRIPTEN_KEEPALIVE double get_perf_lookahead() { return perf_lookahead; }
EMSCRIPTEN_KEEPALIVE void reset_perf() { perf_static = 0; perf_lut = 0; perf_ac3 = 0; perf_gf2 = 0; perf_lookahead = 0; }

static bool rule_disabled[256] = {
    [142] = true, // Jordan Curve (disabled by default, enabled only via explicit lab toggle)
    [144] = true  // Inside/Outside Coloring (disabled by default, enabled only via explicit lab toggle)
};

EMSCRIPTEN_KEEPALIVE
void set_rule_enabled(int rule_id, bool enabled) {
    if (rule_id >= 0 && rule_id < 256) {
        rule_disabled[rule_id] = !enabled;
    }
}

EMSCRIPTEN_KEEPALIVE
void set_all_rules_enabled(bool enabled) {
    for (int i = 0; i < 256; i++) {
        rule_disabled[i] = !enabled;
    }
    if (enabled) {
        // Rules 142 & 144 remain disabled unless explicitly set via set_rule_enabled
        rule_disabled[142] = true;
        rule_disabled[144] = true;
    }
}

EMSCRIPTEN_KEEPALIVE
bool is_rule_enabled(int rule_id) {
    if (rule_id >= 0 && rule_id < 256) {
        return !rule_disabled[rule_id];
    }
    return true;
}

#define IS_RULE_ENABLED(id) ((id) < 0 || (id) >= 256 || !rule_disabled[(id)])

EMSCRIPTEN_KEEPALIVE
void set_lookahead_max_limit(int limit) {
    lookaheadMaxLimit = limit;
}

EMSCRIPTEN_KEEPALIVE
void set_sim_lookahead_max_limit(int limit) {
    simLookaheadMaxLimit = limit;
}

EMSCRIPTEN_KEEPALIVE
void set_solver_difficulty(const char* difficulty) {
    extern int lookaheadMaxLimit;
    extern int solver_max_difficulty;
    if (strcmp(difficulty, "Easy") == 0 || strcmp(difficulty, "easy") == 0) {
        restrictLogicToLocal = true;
        enableGF2 = false;
        enableSimLookahead = false;
        enforceTokiaji = false;
        solver_cp_max_hop_cap = 2;
        solver_eq_adjacent_only = true;
        lookaheadMaxLimit = 0;
        simLookaheadMaxLimit = 5;
        solver_max_difficulty = DIFF_HARD; // Local deduction only (hop depths up to DIFF_HARD)
    } else if (strcmp(difficulty, "Medium") == 0 || strcmp(difficulty, "medium") == 0) {
        restrictLogicToLocal = false;
        enableGF2 = false;
        enableSimLookahead = true;
        enforceTokiaji = true;
        solver_cp_max_hop_cap = 2;
        solver_eq_adjacent_only = true;
        lookaheadMaxLimit = 0;
        simLookaheadMaxLimit = 5;
        solver_max_difficulty = DIFF_GLOBAL_3; // Cap at difficulty 7
    } else if (strcmp(difficulty, "Pure") == 0 || strcmp(difficulty, "pure") == 0) {
        restrictLogicToLocal = false;
        enableGF2 = false;
        enableSimLookahead = false;
        enforceTokiaji = false;
        solver_cp_max_hop_cap = 2;
        solver_eq_adjacent_only = true;
        lookaheadMaxLimit = 0;
        simLookaheadMaxLimit = 0;
        solver_max_difficulty = DIFF_GLOBAL_3; // Pure non-lookahead rules up to DIFF_GLOBAL_3 (Bridge/Corridor/VirtualPath/EarlyLoop)
    } else if (strcmp(difficulty, "Hard") == 0 || strcmp(difficulty, "hard") == 0) {
        restrictLogicToLocal = false;
        enableGF2 = false;
        enableSimLookahead = true;
        enforceTokiaji = false;
        solver_cp_max_hop_cap = 255;
        solver_eq_adjacent_only = false;
        lookaheadMaxLimit = 0;
        simLookaheadMaxLimit = 5;
        solver_max_difficulty = DIFF_EXTREME; // Cap at difficulty 8
    } else if (strcmp(difficulty, "Master") == 0 || strcmp(difficulty, "master") == 0) {
        restrictLogicToLocal = false;
        enableGF2 = true;
        enableSimLookahead = true;
        enforceTokiaji = false;
        solver_cp_max_hop_cap = 255;
        solver_eq_adjacent_only = false;
        lookaheadMaxLimit = 0;
        simLookaheadMaxLimit = 5;
        solver_max_difficulty = DIFF_GLOBAL_4; // Cap at difficulty 9
    }
}


extern int ac3_current_rule_id;
extern int ac3_rule_hit_counts[256];
#define RECORD_AC3_HIT() do { \
    if (!isDoingLookahead && ac3_current_rule_id >= 0 && ac3_current_rule_id < 256) ac3_rule_hit_counts[ac3_current_rule_id]++; \
} while(0)

// Graph adjacency list arrays for loop connection tracing (avoids allocations)
static int adj[MAX_DOTS][4];
static int adjCount[MAX_DOTS];
static bool visitedDots[MAX_DOTS];

// GF(2) Area Parity Solver memory
#define MAX_GF2_EQS 5500
#define MAX_GF2_VARS 5500
#define MAX_GF2_WORDS ((MAX_GF2_VARS + 63) / 64)

static uint64_t global_gf2_matrix[MAX_GF2_EQS][MAX_GF2_WORDS];
static uint8_t global_gf2_constants[MAX_GF2_EQS];
static int global_gf2_pivot[MAX_GF2_EQS];
static int global_gf2_num_eqs;
static int global_gf2_num_vars;
static int global_gf2_words;

static int gf2_update_queue[MAX_EDGES];
static int gf2_queue_head = 0;
static int gf2_queue_tail = 0;
static bool gf2_initialized = false;

static uint64_t check_gf2_matrix_backup[MAX_GF2_EQS][MAX_GF2_WORDS];
static uint8_t check_gf2_constants_backup[MAX_GF2_EQS];
static int check_gf2_pivot_backup[MAX_GF2_EQS];

// BFS cell queue arrays
static int queueR[MAX_CELLS];
static int queueC[MAX_CELLS];
static bool visitedCells[MAX_ROWS][MAX_COLS];

// DSU (Disjoint Set Union) for fast cycle detection
static int dsuParent[MAX_DOTS];
static int dsuRank[MAX_DOTS];

static int colorDsuParent[MAX_CELLS * 2 + 2];
static int colorDsuRank[MAX_CELLS * 2 + 2];

typedef struct {
    int node;
    int parent;
    int rank;
} DSUSave;

static DSUSave dsuHistory[MAX_EDGES * 2];
static int dsuHistoryCount = 0;

static inline void dsuInit() {
    for (int i = 0; i < numDots; i++) {
        dsuParent[i] = i;
        dsuRank[i] = 0;
    }
    dsuHistoryCount = 0;
}

static inline int dsuFind(int i) {
    while (i != dsuParent[i]) {
        i = dsuParent[i];
    }
    return i;
}

static inline bool dsuUnion(int u, int v) {
    int rootU = dsuFind(u);
    int rootV = dsuFind(v);
    if (rootU == rootV) {
        return false; // Cycle detected!
    }
    dsuHistory[dsuHistoryCount++] = (DSUSave){ rootU, dsuParent[rootU], dsuRank[rootU] };
    dsuHistory[dsuHistoryCount++] = (DSUSave){ rootV, dsuParent[rootV], dsuRank[rootV] };
    
    if (dsuRank[rootU] < dsuRank[rootV]) {
        dsuParent[rootU] = rootV;
    } else if (dsuRank[rootU] > dsuRank[rootV]) {
        dsuParent[rootV] = rootU;
    } else {
        dsuParent[rootU] = rootV;
        dsuRank[rootV]++;
    }
    return true;
}

static inline void dsuInitFromCurrent() {
    dsuInit();
    for (int i = 0; i < numEdges; i++) {
        if (edgeStates[i] == 1) {
            int dotA, dotB;
            if (i < numH) {
                int r = i / cols;
                int c = i % cols;
                dotA = r * (cols + 1) + c;
                dotB = dotA + 1;
            } else {
                int vIdx = i - numH;
                int r = vIdx / (cols + 1);
                int c = vIdx % (cols + 1);
                dotA = r * (cols + 1) + c;
                dotB = dotA + (cols + 1);
            }
            dsuUnion(dotA, dotB);
        }
    }
}

static inline void dsuRollback(int checkpoint) {
    while (dsuHistoryCount > checkpoint) {
        DSUSave save = dsuHistory[--dsuHistoryCount];
        dsuParent[save.node] = save.parent;
        dsuRank[save.node] = save.rank;
    }
}

// AC-3 Dirty Stack arrays
static int cellStack[MAX_CELLS * 4];
static int cellStackTop = 0;
static bool cellInStack[MAX_CELLS];

static int dotStack[MAX_DOTS * 4];
static int dotStackTop = 0;
static bool dotInStack[MAX_DOTS];

static inline void pushCell(int r, int c) {
    if (r < 0 || r >= rows || c < 0 || c >= cols) return;
    int idx = r * cols + c;
    if (clues[idx] == -1) return; // Only process cells with clues
    if (!cellInStack[idx]) {
        cellStack[cellStackTop++] = idx;
        cellInStack[idx] = true;
    }
}

static inline int popCell() {
    if (cellStackTop == 0) return -1;
    int idx = cellStack[--cellStackTop];
    cellInStack[idx] = false;
    return idx;
}

static inline void pushDot(int r, int c) {
    if (r < 0 || r > rows || c < 0 || c > cols) return;
    int idx = r * (cols + 1) + c;
    if (!dotInStack[idx]) {
        dotStack[dotStackTop++] = idx;
        dotInStack[idx] = true;
    }
}

static inline int popDot() {
    if (dotStackTop == 0) return -1;
    int idx = dotStack[--dotStackTop];
    dotInStack[idx] = false;
    return idx;
}

// Forward declarations
static inline bool setEdgeState(int edgeIdx, int8_t state);
EMSCRIPTEN_KEEPALIVE bool isSolved();

// Candidate coords structure
typedef struct {
    int r;
    int c;
    double score;
} Candidate;

void init_lut();
bool applyLUT();
void init_boundary_luts();
bool applyBoundaryLUTs();

// --- UNIFIED 4-BIT CORNER-PAIR & 16-STATE LOCAL DEDUCTION ENGINE ---
static uint8_t cpCornerMasks[MAX_DOTS * 4];
static uint8_t cpCornerHops[MAX_DOTS * 4];
static bool cpTablesReady = false;

// --- EDGE PARITY (XOR UNION-FIND) FOR 6-PAIR (CORNER + OPPOSITE/STRAIGHT) DEDUCTION ---
static int16_t eqParent[MAX_EDGES];
static uint8_t eqDiff[MAX_EDGES]; // 0: same as parent, 1: opposite of parent
static int16_t eqNext[MAX_EDGES]; // circular linked list of edges in the same component
static int16_t eqSize[MAX_EDGES];
static uint8_t eqMinR[MAX_EDGES];
static uint8_t eqMaxR[MAX_EDGES];
static uint8_t eqMinC[MAX_EDGES];
static uint8_t eqMaxC[MAX_EDGES];
static bool eqPropagating = false;

static const int CP_PAIR_A[6] = { 0, 0, 0, 1, 1, 2 };
static const int CP_PAIR_B[6] = { 1, 2, 3, 2, 3, 3 };
static uint16_t CP_PAIR_EQ_MASK[6][2]; // [pairIdx][0=same, 1=diff] -> 16-state mask

typedef struct {
    uint8_t cornerMasks[MAX_DOTS * 4];
    uint8_t cornerHops[MAX_DOTS * 4];
    int16_t eqParent[MAX_EDGES];
    uint8_t eqDiff[MAX_EDGES];
    int16_t eqNext[MAX_EDGES];
    int16_t eqSize[MAX_EDGES];
    uint8_t eqMinR[MAX_EDGES];
    uint8_t eqMaxR[MAX_EDGES];
    uint8_t eqMinC[MAX_EDGES];
    uint8_t eqMaxC[MAX_EDGES];
} CpEqBackup;

// Cell bit layout: p in 0..15 -> bit0=T, bit1=R, bit2=B, bit3=L
// Corner state2 = bitV | (bitH << 1): 0:TL=(L,T), 1:TR=(R,T), 2:BL=(L,B), 3:BR=(R,B)
static uint16_t CP_CELL_CLUE_MASK[4];
static uint16_t CP_EDGE_MASK[4][3];
static uint16_t CP_CELL_CORNER_MASK[4][16];
static uint32_t CP_CELL_OUT_LO[256];
static uint32_t CP_CELL_OUT_HI[256];

// Vertex bit layout: p in 0..15 -> bit0=U, bit1=D, bit2=L, bit3=R
// Corner state2 = bitV | (bitH << 1): 0:NW=(U,L), 1:NE=(U,R), 2:SW=(D,L), 3:SE=(D,R)
static uint16_t CP_VERT_VALID_MASK = 0;
static uint16_t CP_VERT_CORNER_MASK[4][16];
static uint32_t CP_VERT_OUT_LO[256];
static uint32_t CP_VERT_OUT_HI[256];

static void cpInitTables() {
    if (cpTablesReady) return;
    cpTablesReady = true;

    for (int k = 0; k < 4; k++) CP_CELL_CLUE_MASK[k] = 0;
    CP_VERT_VALID_MASK = 0;
    for (int k = 0; k < 6; k++) {
        CP_PAIR_EQ_MASK[k][0] = 0;
        CP_PAIR_EQ_MASK[k][1] = 0;
    }
    for (int e = 0; e < 4; e++) {
        for (int s = 0; s < 3; s++) CP_EDGE_MASK[e][s] = 0;
        for (int m = 0; m < 16; m++) {
            CP_CELL_CORNER_MASK[e][m] = 0;
            CP_VERT_CORNER_MASK[e][m] = 0;
        }
    }

    uint32_t cellPatOut[16];
    uint32_t vertPatOut[16];

    for (int p = 0; p < 16; p++) {
        int b0 = p & 1;
        int b1 = (p >> 1) & 1;
        int b2 = (p >> 2) & 1;
        int b3 = (p >> 3) & 1;
        int sum = b0 + b1 + b2 + b3;

        if (sum < 4) CP_CELL_CLUE_MASK[sum] |= (1u << p);
        if (sum == 0 || sum == 2) CP_VERT_VALID_MASK |= (1u << p);

        int bits[4] = { b0, b1, b2, b3 };
        for (int k = 0; k < 6; k++) {
            int rel = bits[CP_PAIR_A[k]] ^ bits[CP_PAIR_B[k]];
            CP_PAIR_EQ_MASK[k][rel] |= (1u << p);
        }
        for (int e = 0; e < 4; e++) {
            CP_EDGE_MASK[e][1] |= (1u << p);
            if (bits[e] == 0) CP_EDGE_MASK[e][0] |= (1u << p);
            else CP_EDGE_MASK[e][2] |= (1u << p);
        }

        int cc[4] = {
            b3 | (b0 << 1),
            b1 | (b0 << 1),
            b3 | (b2 << 1),
            b1 | (b2 << 1)
        };
        for (int m = 0; m < 16; m++) {
            for (int q = 0; q < 4; q++) {
                if ((m >> cc[q]) & 1) CP_CELL_CORNER_MASK[q][m] |= (1u << p);
            }
        }

        cellPatOut[p] =
            ((1u << b0) << 0) | ((1u << b1) << 2) | ((1u << b2) << 4) | ((1u << b3) << 6) |
            ((1u << cc[0]) << 8) | ((1u << cc[1]) << 12) | ((1u << cc[2]) << 16) | ((1u << cc[3]) << 20);

        int vc[4] = {
            b0 | (b2 << 1),
            b0 | (b3 << 1),
            b1 | (b2 << 1),
            b1 | (b3 << 1)
        };
        for (int m = 0; m < 16; m++) {
            for (int q = 0; q < 4; q++) {
                if ((m >> vc[q]) & 1) CP_VERT_CORNER_MASK[q][m] |= (1u << p);
            }
        }

        vertPatOut[p] =
            ((1u << b0) << 0) | ((1u << b1) << 2) | ((1u << b2) << 4) | ((1u << b3) << 6) |
            ((1u << vc[0]) << 8) | ((1u << vc[1]) << 12) | ((1u << vc[2]) << 16) | ((1u << vc[3]) << 20);
    }

    for (int byteVal = 0; byteVal < 256; byteVal++) {
        uint32_t cLo = 0, cHi = 0, vLo = 0, vHi = 0;
        for (int bit = 0; bit < 8; bit++) {
            if ((byteVal >> bit) & 1) {
                cLo |= cellPatOut[bit];
                cHi |= cellPatOut[bit + 8];
                vLo |= vertPatOut[bit];
                vHi |= vertPatOut[bit + 8];
            }
        }
        CP_CELL_OUT_LO[byteVal] = cLo;
        CP_CELL_OUT_HI[byteVal] = cHi;
        CP_VERT_OUT_LO[byteVal] = vLo;
        CP_VERT_OUT_HI[byteVal] = vHi;
    }
}

static inline void eqInitEdgeBox(int e) {
    if (cols <= 0) return;
    if (e < numH) {
        uint8_t r = (uint8_t)(e / cols);
        uint8_t c = (uint8_t)(e % cols);
        eqMinR[e] = r; eqMaxR[e] = r;
        eqMinC[e] = c; eqMaxC[e] = (uint8_t)(c + 1);
    } else {
        int v = e - numH;
        uint8_t r = (uint8_t)(v / (cols + 1));
        uint8_t c = (uint8_t)(v % (cols + 1));
        eqMinR[e] = r; eqMaxR[e] = (uint8_t)(r + 1);
        eqMinC[e] = c; eqMaxC[e] = c;
    }
}

static inline void eqReset() {
    for (int i = 0; i < numEdges; i++) {
        eqParent[i] = (int16_t)i;
        eqDiff[i] = 0;
        eqNext[i] = (int16_t)i;
        eqSize[i] = 1;
        eqInitEdgeBox(i);
    }
    eqPropagating = false;
}

static inline void cpReset() {
    memset(cpCornerMasks, 0xF, numDots * 4);
    memset(cpCornerHops, 0, numDots * 4);
    eqReset();
}

static inline void cpSaveState(CpEqBackup* b) {
    memcpy(b->cornerMasks, cpCornerMasks, numDots * 4);
    memcpy(b->cornerHops, cpCornerHops, numDots * 4);
    memcpy(b->eqParent, eqParent, numEdges * sizeof(int16_t));
    memcpy(b->eqDiff, eqDiff, numEdges);
    memcpy(b->eqNext, eqNext, numEdges * sizeof(int16_t));
    memcpy(b->eqSize, eqSize, numEdges * sizeof(int16_t));
    memcpy(b->eqMinR, eqMinR, numEdges);
    memcpy(b->eqMaxR, eqMaxR, numEdges);
    memcpy(b->eqMinC, eqMinC, numEdges);
    memcpy(b->eqMaxC, eqMaxC, numEdges);
}

static inline void cpRestoreState(const CpEqBackup* b) {
    memcpy(cpCornerMasks, b->cornerMasks, numDots * 4);
    memcpy(cpCornerHops, b->cornerHops, numDots * 4);
    memcpy(eqParent, b->eqParent, numEdges * sizeof(int16_t));
    memcpy(eqDiff, b->eqDiff, numEdges);
    memcpy(eqNext, b->eqNext, numEdges * sizeof(int16_t));
    memcpy(eqSize, b->eqSize, numEdges * sizeof(int16_t));
    memcpy(eqMinR, b->eqMinR, numEdges);
    memcpy(eqMaxR, b->eqMaxR, numEdges);
    memcpy(eqMinC, b->eqMinC, numEdges);
    memcpy(eqMaxC, b->eqMaxC, numEdges);
    eqPropagating = false;
}

static inline int eqFind(int x, uint8_t* outDiff) {
    uint8_t d = 0;
    int r = x;
    while (eqParent[r] != r) {
        d ^= eqDiff[r];
        r = eqParent[r];
    }
    int cur = x;
    uint8_t curD = d;
    while (eqParent[cur] != r) {
        int nxt = eqParent[cur];
        uint8_t edgeD = eqDiff[cur];
        eqParent[cur] = (int16_t)r;
        eqDiff[cur] = curD;
        curD ^= edgeD;
        cur = nxt;
    }
    *outDiff = d;
    return r;
}

// Precompute LUTs automatically when the WASM module is loaded
__attribute__((constructor))
void precompute_luts_on_startup() {
    init_lut();
    init_boundary_luts();
    cpInitTables();
}

// API functions
EMSCRIPTEN_KEEPALIVE
void init_grid(int r, int c) {
    init_lut();
    init_boundary_luts();
    cpInitTables();
    rows = r;
    cols = c;
    numH = (r + 1) * c;
    numV = r * (c + 1);
    numEdges = numH + numV;
    numDots = (r + 1) * (c + 1);
    memset(edgeStates, 0, sizeof(edgeStates));
    memset(clues, -1, sizeof(clues));
    edgeStates[numEdges] = -1; // Sentinel edge
    cpReset();
}

EMSCRIPTEN_KEEPALIVE
int8_t* get_edge_states_ptr() {
    return edgeStates;
}

EMSCRIPTEN_KEEPALIVE
int8_t* get_clues_ptr() {
    return clues;
}

int deduction_history[MAX_EDGES * 2];
const char* deduction_rule_names[MAX_EDGES * 2];
int deduction_history_count = 0;

// AC3 Sub-profiling
double ac3_rule_times[256];
int ac3_rule_hit_counts[256];
int ac3_current_rule_id = -1;
double ac3_t_start = 0;
int ac3_current_difficulty_limit = DIFF_LOOKAHEAD;
int solver_max_difficulty = DIFF_LOOKAHEAD;
int last_solved_max_difficulty = 0;

static int get_min_required_difficulty(const char* difficulty) {
    if (strcmp(difficulty, "Easy") == 0 || strcmp(difficulty, "easy") == 0) {
        return 1;
    } else if (strcmp(difficulty, "Medium") == 0 || strcmp(difficulty, "medium") == 0) {
        return DIFF_GLOBAL_2; // 6以上 (早期閉路禁止, Jordan Curve, 軽量Lookahead LoopOnly等)
    } else if (strcmp(difficulty, "Pure") == 0 || strcmp(difficulty, "pure") == 0) {
        return DIFF_GLOBAL_2; // 6以上 (早期閉路禁止・仮想パス・回廊・橋連結性まで、先読み/LUT/GF2なし)
    } else if (strcmp(difficulty, "Hard") == 0 || strcmp(difficulty, "hard") == 0) {
        return DIFF_GLOBAL_3; // 7以上 (または DIFF_EXTREME 8)
    } else if (strcmp(difficulty, "Master") == 0 || strcmp(difficulty, "master") == 0) {
        return DIFF_EXTREME; // 8以上 (LUT推論, 軽量Lookahead Endpoint, GF2方程式パリティ等)
    }
    return 1;
}

EMSCRIPTEN_KEEPALIVE const char* get_ac3_rule_name(int idx) {
    switch (idx) {
        case 101: return "Basic (Cell Clue)";
        case 102: return "Basic (Dot Line Limit)";
        case 103: return "Basic (Dot Constraint)";
        case 104: return "Basic (0 All Crosses)";
        case 111: return "Local (Corner-Pair Hop 1-2)";
        case 112: return "Easy (Corner 3)";
        case 113: return "Easy (Adjacent 3s)";
        case 115: return "Medium (Clue 2 Diagonal Entry)";
        case 121: return "Local (Corner-Pair Hop 3-4)";
        case 122: return "Medium (Diagonal 1)";
        case 123: return "Medium (Diagonal 3)";
        case 124: return "Medium (Universal SLE)";
        case 125: return "Medium (General 2 XOR)";
        case 126: return "Medium (Corner Dot Heuristic)";
        case 130: return "Local (Edge Parity Pair)";
        case 131: return "Local (Corner-Pair Deep Chain)";
        case 132: return "Hard (Corner 2 Pair)";
        case 133: return "Hard (Advanced 2)";
        case 134: return "Hard (Line entering 3)";
        case 135: return "Hard (Line entering 1)";
        case 136: return "Hard (Clue 2 Early SLE)";
        case 137: return "Hard (2 and 3 Diagonal)";
        case 138: return "Hard (Dot Border Theorem)";
        case 139: return "Hard (Diag 2 Opposite External Lines)";
        case 140: return "Hard (Diag 2-3 Outer X/Line)";
        case 141: return "Global (Early Closed Loop)";
        case 142: return "Global (Jordan Curve)";
        case 143: return "Global (Virtual Path Loop Prevention)";
        case 144: return "Global (Inside/Outside Coloring)";
        case 145: return "Global (Corridor Method)";
        case 151: return "Global (GF2 Parity)";
        case 152: return "Global (Bridge Connectivity)";
        case 153: return "Global (Loop Sim-Lookahead)";
        case 154: return "Extreme (Contradiction Sim-Lookahead)";
        case 155: return "Global (Full Sim-Lookahead)";
        case 161: return "Extreme (LUT Deduction)";
        case 200: return "Lookahead (Depth)";
        case 201: return "Lookahead (Forcing)";
        default: return "";
    }
}
EMSCRIPTEN_KEEPALIVE double get_ac3_rule_time(int idx) {
    if (idx < 0 || idx >= 256) return 0;
    return ac3_rule_times[idx];
}
EMSCRIPTEN_KEEPALIVE int get_ac3_rule_hit_count(int idx) {
    if (idx < 0 || idx >= 256) return 0;
    return ac3_rule_hit_counts[idx];
}
EMSCRIPTEN_KEEPALIVE int get_ac3_rule_count() { return 256; }
EMSCRIPTEN_KEEPALIVE void reset_ac3_rule_times() {
    for (int i = 0; i < 256; i++) {
        ac3_rule_times[i] = 0;
        ac3_rule_hit_counts[i] = 0;
    }
}

#ifndef ENABLE_PROFILING
#define ENABLE_PROFILING 0
#endif
#if ENABLE_PROFILING
#define RECORD_AC3_TIME(new_id) do { \
    double _t = emscripten_get_now(); \
    if (ac3_current_rule_id >= 0 && ac3_current_rule_id < 256) ac3_rule_times[ac3_current_rule_id] += (_t - ac3_t_start); \
    ac3_t_start = _t; \
    ac3_current_rule_id = (new_id); \
    const char* _n = get_ac3_rule_name(new_id); \
    if (_n[0] != '\0') current_rule_name = _n; \
} while(0)
#else
#define RECORD_AC3_TIME(new_id) do { \
    ac3_current_rule_id = (new_id); \
    const char* _n = get_ac3_rule_name(new_id); \
    if (_n[0] != '\0') current_rule_name = _n; \
} while(0)
#endif

#ifdef DEBUG_MODE
#define AC3_RETURN_FALSE do { \
    RECORD_AC3_TIME(-1); \
    if (isDoingLookahead) { \
        printf("[DEBUG CONTRADICTION] AC3_RETURN_FALSE triggered in lookahead at line %d (Rule: %s, cell: %d, dot: %d)\n", \
               __LINE__, dbgSource, dbgCell, dbgDot); \
    } \
    return false; \
} while(0)
#else
#define AC3_RETURN_FALSE do { RECORD_AC3_TIME(-1); return false; } while(0)
#endif
#define AC3_RETURN_TRUE do { RECORD_AC3_TIME(-1); return true; } while(0)

const char* current_rule_name = "不明なルール";

EMSCRIPTEN_KEEPALIVE const char* get_last_applied_rule_name() {
    return current_rule_name;
}

// --- Deduction Logging for Analysis ---
typedef struct {
    int edgeIdx;
    int ruleId;
    int depth; // lookahead depth (0 for base logic)
    int state; // 1 (line) or -1 (cross)
} DeductionLog;

DeductionLog deduction_logs[MAX_EDGES * 2];
int deduction_log_count = 0;
bool enable_deduction_logging = false;
int current_lookahead_depth = 0;

int ac3_breakpoint_rule_id = -1;
bool ac3_breakpoint_triggered = false;

EMSCRIPTEN_KEEPALIVE
void set_breakpoint_rule_id(int rule_id) {
    ac3_breakpoint_rule_id = rule_id;
    ac3_breakpoint_triggered = false;
}

EMSCRIPTEN_KEEPALIVE
int is_breakpoint_triggered() {
    return ac3_breakpoint_triggered ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE
int get_first_deduced_edge() {
    if (deduction_history_count > 0) {
        return deduction_history[0];
    }
    return -1;
}

EMSCRIPTEN_KEEPALIVE
const char* get_first_deduced_rule_name() {
    if (deduction_history_count > 0) {
        return deduction_rule_names[0];
    }
    return "不明";
}

EMSCRIPTEN_KEEPALIVE
void set_random_seed(unsigned int seed) {
    srand(seed);
}

// Inline coordinate mappings
static inline int getClue(int r, int c) {
    if (r < 0 || r >= rows || c < 0 || c >= cols) return -1;
    return clues[r * cols + c];
}

static inline int getHEdgeIndex(int r, int c) {
    if (r < 0 || r > rows || c < 0 || c >= cols) return numEdges;
    return r * cols + c;
}

static inline int getVEdgeIndex(int r, int c) {
    if (r < 0 || r >= rows || c < 0 || c > cols) return numEdges;
    return numH + r * (cols + 1) + c;
}

static inline void getCellEdges(int r, int c, int* outEdges) {
    outEdges[0] = r * cols + c;                         // top
    outEdges[1] = numH + r * (cols + 1) + (c + 1);      // right
    outEdges[2] = (r + 1) * cols + c;                     // bottom
    outEdges[3] = numH + r * (cols + 1) + c;            // left
}

static inline int getDotEdges(int r, int c, int* outEdges) {
    outEdges[0] = getVEdgeIndex(r - 1, c);     // Up
    outEdges[1] = getVEdgeIndex(r, c);         // Down
    outEdges[2] = getHEdgeIndex(r, c - 1);     // Left
    outEdges[3] = getHEdgeIndex(r, c);         // Right
    return 4;
}

static inline int8_t getEdgeState(int edgeIdx) {
    if (edgeIdx < 0 || edgeIdx >= numEdges) return -1;
    return edgeStates[edgeIdx];
}

bool ac3_progress_flag = false;

static inline bool eqPropagateEdge(int edgeIdx, int8_t state);

static inline bool setEdgeState_real(int edgeIdx, int8_t state, int line_no) {
#ifdef DEBUG_MODE
    if (debug_compare_solved && edgeIdx >= 0 && edgeIdx < numEdges) {
        bool isPropagation = !isDoingLookahead || (cellStackTop > 0 || dotStackTop > 0);
        if (isPropagation) {
            int8_t correct = debug_solved_states[edgeIdx];
            if (correct != 0 && state != correct) {
                printf("[DEBUG DEVIATION] Edge %d (r=%d, c=%d, type=%s) tried to set to %d, but correct is %d. Rule: %s (id: %d), Line: %d\n",
                       edgeIdx, 
                       (edgeIdx < numH) ? (edgeIdx / cols) : ((edgeIdx - numH) / (cols + 1)),
                       (edgeIdx < numH) ? (edgeIdx % cols) : ((edgeIdx - numH) % (cols + 1)),
                       (edgeIdx < numH) ? "H" : "V",
                       state, correct, 
                       dbgSource, ac3_current_rule_id, line_no);
            }
        }
    }
#endif
    if (edgeIdx == numEdges) return state == -1; // Sentinel edge must be cross
    if (edgeIdx < 0 || edgeIdx > numEdges) {
        printf("[C ERROR] Invalid edge index %d (max %d) at line %d\n", edgeIdx, numEdges, line_no);
        return false;
    }
    if (ac3_current_rule_id > 0 && ac3_current_rule_id < 256 && rule_disabled[ac3_current_rule_id]) {
        return true; // Rule is disabled by user, skip applying change
    }
    if (edgeStates[edgeIdx] == state) return true; // Already set to this state
    if (edgeStates[edgeIdx] != 0) {
#ifdef DEBUG_MODE
        if (isDoingLookahead) {
            printf("[DEBUG CONTRADICTION] setEdgeState_real contradiction: edge %d already %d, tried to set to %d (Line: %d, Rule: %s, cell: %d, dot: %d)\n",
                   edgeIdx, edgeStates[edgeIdx], state, line_no, dbgSource, dbgCell, dbgDot);
        }
#endif
        return false;    // Contradiction
    }
    
    if (isDoingLookahead && lookaheadMaxLimit > 0 && lookaheadConfirmedCount >= lookaheadMaxLimit) {
        return true; // Limit reached: treat as success but do NOT change state to avoid wasteful AC-3 propagation
    }
    
    edgeStates[edgeIdx] = state;
    ac3_progress_flag = true;
    RECORD_AC3_HIT();
    
    if (enable_deduction_logging && !isDoingLookahead && deduction_log_count < MAX_EDGES * 2) {
        deduction_logs[deduction_log_count].edgeIdx = edgeIdx;
        deduction_logs[deduction_log_count].ruleId = ac3_current_rule_id;
        deduction_logs[deduction_log_count].depth = 0;
        deduction_logs[deduction_log_count].state = state;
        deduction_log_count++;

        if (ac3_breakpoint_rule_id != -1 && ac3_current_rule_id == ac3_breakpoint_rule_id) {
            ac3_breakpoint_triggered = true;
        }
    }
    
    if (deduction_history_count < MAX_EDGES * 2) {
        deduction_rule_names[deduction_history_count] = current_rule_name;
        deduction_history[deduction_history_count++] = edgeIdx;
    }
    
    if (isDoingLookahead && lookaheadMaxLimit > 0) {
        lookaheadConfirmedCount++;
    }
    
    if (state == 1) {
        int dotA, dotB;
        if (edgeIdx < numH) {
            int r = edgeIdx / cols;
            int c = edgeIdx % cols;
            dotA = r * (cols + 1) + c;
            dotB = dotA + 1;
        } else {
            int vIdx = edgeIdx - numH;
            int r = vIdx / (cols + 1);
            int c = vIdx % (cols + 1);
            dotA = r * (cols + 1) + c;
            dotB = dotA + (cols + 1);
        }
        if (!dsuUnion(dotA, dotB)) {
            // Cycle closed! Check if it's a valid complete solved loop
            edgeStates[edgeIdx] = 1;
            bool solved = isSolved();
            edgeStates[edgeIdx] = 0;
            if (!solved) {
#ifdef DEBUG_MODE
                if (isDoingLookahead) {
                    printf("[DEBUG CONTRADICTION] setEdgeState_real Premature loop closed at edge %d (Line: %d, Rule: %s, cell: %d, dot: %d)\n",
                           edgeIdx, line_no, dbgSource, dbgCell, dbgDot);
                }
#endif
                return false; // Contradiction: Premature loop closed!
            }
        }
    }

    edgeStates[edgeIdx] = state;
    // Local stack propagation
    if (edgeIdx < numH) {
        int r = edgeIdx / cols;
        int c = edgeIdx % cols;
        pushCell(r - 1, c);
        pushCell(r, c);
        pushDot(r, c);
        pushDot(r, c + 1);
    } else {
        int vIdx = edgeIdx - numH;
        int r = vIdx / (cols + 1);
        int c = vIdx % (cols + 1);
        pushCell(r, c - 1);
        pushCell(r, c);
        pushDot(r, c);
        pushDot(r + 1, c);
    }
    
    if (gf2_initialized && gf2_queue_tail < MAX_EDGES) {
        gf2_update_queue[gf2_queue_tail++] = edgeIdx;
    }

    if (!eqPropagateEdge(edgeIdx, state)) return false;
    
    return true;
}

#define setEdgeState(idx, st) setEdgeState_real(idx, st, __LINE__)

static inline void eqPushEdgeNeighbors(int edgeIdx) {
    if (edgeIdx < numH) {
        int r = edgeIdx / cols;
        int c = edgeIdx % cols;
        pushCell(r - 1, c);
        pushCell(r, c);
        pushDot(r, c);
        pushDot(r, c + 1);
    } else {
        int vIdx = edgeIdx - numH;
        int r = vIdx / (cols + 1);
        int c = vIdx % (cols + 1);
        pushCell(r, c - 1);
        pushCell(r, c);
        pushDot(r, c);
        pushDot(r + 1, c);
    }
}

static inline bool eqPropagateEdge(int edgeIdx, int8_t state) {
    if (eqPropagating || !IS_RULE_ENABLED(130)) return true;
    if (!isDoingLookahead && ac3_current_difficulty_limit < DIFF_HARD) return true;
    if (edgeIdx < 0 || edgeIdx >= numEdges) return true;
    uint8_t de = 0;
    int r = eqFind(edgeIdx, &de);
    if (eqSize[r] <= 1) return true;
    if (isDoingLookahead && lookaheadMaxLimit > 0 && lookaheadConfirmedCount >= lookaheadMaxLimit) return true;

    eqPropagating = true;
    int prevRule = ac3_current_rule_id;
    bool limitReached = false;
    int cur = eqNext[edgeIdx];
    while (cur != edgeIdx) {
        uint8_t du = 0;
        eqFind(cur, &du);
        int8_t expected = (du ^ de) ? -state : state;
        if (edgeStates[cur] == 0) {
            if (ac3_current_rule_id != 130) RECORD_AC3_TIME(130);
            if (!setEdgeState(cur, expected)) {
                if (prevRule != ac3_current_rule_id && prevRule >= 0) RECORD_AC3_TIME(prevRule);
                eqPropagating = false;
                return false;
            }
            if (isDoingLookahead && lookaheadMaxLimit > 0 && lookaheadConfirmedCount >= lookaheadMaxLimit) {
                limitReached = true;
                break;
            }
        } else if (edgeStates[cur] != expected) {
            if (prevRule != ac3_current_rule_id && prevRule >= 0) RECORD_AC3_TIME(prevRule);
            eqPropagating = false;
            return false;
        }
        cur = eqNext[cur];
    }
    if (!limitReached) {
        // All edges in this component are now decided and consistent; dissolve component to O(1)
        int u = edgeIdx;
        while (true) {
            int nxt = eqNext[u];
            eqParent[u] = (int16_t)u;
            eqDiff[u] = 0;
            eqNext[u] = (int16_t)u;
            eqSize[u] = 1;
            eqInitEdgeBox(u);
            if (nxt == edgeIdx) break;
            u = nxt;
        }
    }
    if (prevRule != ac3_current_rule_id && prevRule >= 0) RECORD_AC3_TIME(prevRule);
    eqPropagating = false;
    return true;
}

static inline bool eqUnite(int e1, int e2, uint8_t rel) {
    if (e1 < 0 || e1 >= numEdges || e2 < 0 || e2 >= numEdges || e1 == e2) return true;
    uint8_t d1 = 0, d2 = 0;
    int r1 = eqFind(e1, &d1);
    int r2 = eqFind(e2, &d2);
    if (r1 == r2) {
        return ((d1 ^ d2) == rel);
    }
    uint8_t newMinR = (eqMinR[r1] < eqMinR[r2]) ? eqMinR[r1] : eqMinR[r2];
    uint8_t newMaxR = (eqMaxR[r1] > eqMaxR[r2]) ? eqMaxR[r1] : eqMaxR[r2];
    uint8_t newMinC = (eqMinC[r1] < eqMinC[r2]) ? eqMinC[r1] : eqMinC[r2];
    uint8_t newMaxC = (eqMaxC[r1] > eqMaxC[r2]) ? eqMaxC[r1] : eqMaxC[r2];
    if (solver_eq_adjacent_only) {
        uint8_t rSpan = (uint8_t)(newMaxR - newMinR);
        uint8_t cSpan = (uint8_t)(newMaxC - newMinC);
        if (!((rSpan <= 1 && cSpan <= 2) || (rSpan <= 2 && cSpan <= 1))) {
            return true; // Easy/Medium/Pure: 隣り合う2マス以内（1x2 または 2x1）に限定
        }
    }
    if (eqSize[r1] < eqSize[r2]) {
        int tmpR = r1; r1 = r2; r2 = tmpR;
        uint8_t tmpD = d1; d1 = d2; d2 = tmpD;
        int tmpE = e1; e1 = e2; e2 = tmpE;
    }
    eqParent[r2] = (int16_t)r1;
    eqDiff[r2] = d1 ^ d2 ^ rel;
    eqSize[r1] += eqSize[r2];
    eqMinR[r1] = newMinR;
    eqMaxR[r1] = newMaxR;
    eqMinC[r1] = newMinC;
    eqMaxC[r1] = newMaxC;

    int cur = r2;
    do {
        eqPushEdgeNeighbors(cur);
        cur = eqNext[cur];
    } while (cur != r2);

    int16_t tmpNext = eqNext[r1];
    eqNext[r1] = eqNext[r2];
    eqNext[r2] = tmpNext;

    if (edgeStates[e1] != 0) {
        if (!eqPropagateEdge(e1, edgeStates[e1])) return false;
    } else if (edgeStates[e2] != 0) {
        if (!eqPropagateEdge(e2, edgeStates[e2])) return false;
    }
    return true;
}

// --- LIGHTWEIGHT SIMULATIVE LOOKAHEAD (PREMATURE LOOP & BASIC RULE FORCING) ---
#define MAX_SIM_EDGES MAX_EDGES
static int simEdges[MAX_SIM_EDGES];
static int simStackTop = 0;
static int simQueue[MAX_SIM_EDGES * 2];
static int simQueueHead = 0;
static int simQueueTail = 0;

static inline bool setSimEdgeState(int edgeIdx, int8_t state) {
    if (edgeIdx < 0 || edgeIdx >= numEdges) return true;
    if (edgeStates[edgeIdx] == state) return true;
    if (edgeStates[edgeIdx] != 0) {
#ifdef DEBUG_MODE
        printf("[DEBUG SIM CONTRADICTION] setSimEdgeState: edge %d already %d, tried to set to %d\n", edgeIdx, edgeStates[edgeIdx], state);
#endif
        return false; // Contradiction
    }
    
    if (simStackTop < MAX_SIM_EDGES) {
        simEdges[simStackTop] = edgeIdx;
        simStackTop++;
    } else {
#ifdef DEBUG_MODE
        printf("[DEBUG SIM CONTRADICTION] setSimEdgeState: stack overflow at edge %d (simStackTop=%d, MAX=%d)\n", edgeIdx, simStackTop, MAX_SIM_EDGES);
#endif
        return false; // Stack overflow -> contradiction for safety
    }
    
    edgeStates[edgeIdx] = state;
    
    if (state == 1) {
        int dotA, dotB;
        if (edgeIdx < numH) {
            int r = edgeIdx / cols;
            int c = edgeIdx % cols;
            dotA = r * (cols + 1) + c;
            dotB = dotA + 1;
        } else {
            int vIdx = edgeIdx - numH;
            int r = vIdx / (cols + 1);
            int c = vIdx % (cols + 1);
            dotA = r * (cols + 1) + c;
            dotB = dotA + (cols + 1);
        }
        if (!dsuUnion(dotA, dotB)) {
            // Loop closed! Check if it's a valid complete solved loop
            if (!isSolved()) {
#ifdef DEBUG_MODE
                printf("[DEBUG SIM CONTRADICTION] setSimEdgeState: Premature loop closed at edge %d\n", edgeIdx);
#endif
                return false; // Contradiction: Premature loop closed!
            }
        }
    }
    
    if (simQueueTail < MAX_SIM_EDGES * 2) {
        simQueue[simQueueTail++] = edgeIdx;
    }
    return true;
}

static inline bool deductLightweight(int startEdge, int8_t startState, bool loopDetectionOnly) {
    bool old_lookahead = isDoingLookahead;
    isDoingLookahead = true;
    simStackTop = 0;
    simQueueHead = 0;
    simQueueTail = 0;
    int checkpoint = dsuHistoryCount;
    
    if (!setSimEdgeState(startEdge, startState)) {
        dsuRollback(checkpoint);
        for (int i = simStackTop - 1; i >= 0; i--) {
            edgeStates[simEdges[i]] = 0;
        }
        isDoingLookahead = old_lookahead;
        return false;
    }
    
    bool contradiction = false;
    while (simQueueHead < simQueueTail) {
        if (simLookaheadMaxLimit > 0 && simStackTop >= simLookaheadMaxLimit) {
            break; // Stop lightweight lookahead propagation beyond depth limit
        }
        int e = simQueue[simQueueHead++];
        
        // 1. Check adjacent cells
        int cellCount = 0;
        int cells[2];
        if (e < numH) {
            int r = e / cols;
            int c = e % cols;
            if (r > 0) cells[cellCount++] = (r - 1) * cols + c;
            if (r < rows) cells[cellCount++] = r * cols + c;
        } else {
            int vIdx = e - numH;
            int r = vIdx / (cols + 1);
            int c = vIdx % (cols + 1);
            if (c > 0) cells[cellCount++] = r * cols + (c - 1);
            if (c < cols) cells[cellCount++] = r * cols + c;
        }
        
        for (int i = 0; i < cellCount; i++) {
            int cc = cells[i];
            int clue = clues[cc];
            if (clue == -1) continue;
            
            int cr = cc / cols;
            int cc_col = cc % cols;
            int cEdges[4];
            cEdges[0] = cr * cols + cc_col; // Top
            cEdges[1] = numH + cr * (cols + 1) + (cc_col + 1); // Right
            cEdges[2] = (cr + 1) * cols + cc_col; // Bottom
            cEdges[3] = numH + cr * (cols + 1) + cc_col; // Left
            
            int lines = 0;
            int crosses = 0;
            int undecidedCount = 0;
            int undecided[4];
            
            for (int j = 0; j < 4; j++) {
                int ce = cEdges[j];
                if (edgeStates[ce] == 1) lines++;
                else if (edgeStates[ce] == -1) crosses++;
                else undecided[undecidedCount++] = ce;
            }
            
            if (lines > clue || crosses > (4 - clue)) {
                if (loopDetectionOnly) continue; // Skip contradiction in loop-only mode
#ifdef DEBUG_MODE
                printf("[DEBUG SIM CONTRADICTION] Cell %d (clue %d) contradiction: lines=%d, crosses=%d\n", cc, clue, lines, crosses);
#endif
                contradiction = true;
                break;
            }
            
            if (undecidedCount > 0) {
                if (lines == clue) {
                    for (int j = 0; j < undecidedCount; j++) {
                        if (!setSimEdgeState(undecided[j], -1)) {
                            if (loopDetectionOnly) { /* loop detected via propagation */ }
                            contradiction = true; break;
                        }
                    }
                } else if (crosses == (4 - clue)) {
                    for (int j = 0; j < undecidedCount; j++) {
                        if (!setSimEdgeState(undecided[j], 1)) {
                            if (loopDetectionOnly) { /* loop detected via propagation */ }
                            contradiction = true; break;
                        }
                    }
                }
            }
            if (contradiction) break;
        }
        if (contradiction) break;
        
        // 2. Check connected dots
        int dotA, dotB;
        if (e < numH) {
            int r = e / cols;
            int c = e % cols;
            dotA = r * (cols + 1) + c;
            dotB = dotA + 1;
        } else {
            int vIdx = e - numH;
            int r = vIdx / (cols + 1);
            int c = vIdx % (cols + 1);
            dotA = r * (cols + 1) + c;
            dotB = dotA + (cols + 1);
        }
        
        int dots[2] = {dotA, dotB};
        for (int i = 0; i < 2; i++) {
            int d = dots[i];
            int dr = d / (cols + 1);
            int dc = d % (cols + 1);
            
            int dEdges[4];
            int dEdgesCount = getDotEdges(dr, dc, dEdges);
            
            int lines = 0;
            int crosses = 0;
            int undecidedCount = 0;
            int undecided[4];
            
            for (int j = 0; j < dEdgesCount; j++) {
                int de = dEdges[j];
                if (de < 0 || de >= numEdges) {
                    crosses++;
                    continue;
                }
                if (edgeStates[de] == 1) lines++;
                else if (edgeStates[de] == -1) crosses++;
                else undecided[undecidedCount++] = de;
            }
            
            if (lines > 2) {
                if (loopDetectionOnly) continue; // Skip contradiction in loop-only mode
#ifdef DEBUG_MODE
                printf("[DEBUG SIM CONTRADICTION] Dot %d (dr=%d, dc=%d) contradiction: lines=%d > 2\n", d, dr, dc, lines);
#endif
                contradiction = true;
                break;
            }
            if (lines == 1 && undecidedCount == 0) {
                if (loopDetectionOnly) continue; // Skip dead-end contradiction in loop-only mode
#ifdef DEBUG_MODE
                printf("[DEBUG SIM CONTRADICTION] Dot %d (dr=%d, dc=%d) contradiction: Dead end (lines=1, undecided=0)\n", d, dr, dc);
#endif
                contradiction = true;
                break;
            }
            
            if (lines == 2) {
                for (int j = 0; j < undecidedCount; j++) {
                    if (!setSimEdgeState(undecided[j], -1)) { contradiction = true; break; }
                }
            } else if (lines == 1 && undecidedCount == 1) {
                if (!setSimEdgeState(undecided[0], 1)) { contradiction = true; break; }
            } else if (lines == 0 && undecidedCount == 1) {
                if (!setSimEdgeState(undecided[0], -1)) { contradiction = true; break; }
            }
            if (contradiction) break;
        }
        if (contradiction) break;
    }
    
    dsuRollback(checkpoint);
    for (int i = simStackTop - 1; i >= 0; i--) {
        edgeStates[simEdges[i]] = 0;
    }
    isDoingLookahead = old_lookahead;
    return !contradiction;
}

// Helper: check if an undecided edge is adjacent to an existing line (extends from endpoint)
static inline bool isAdjacentToLine(int edgeIdx) {
    int dotA, dotB;
    if (edgeIdx < numH) {
        int r = edgeIdx / cols;
        int c = edgeIdx % cols;
        dotA = r * (cols + 1) + c;
        dotB = dotA + 1;
    } else {
        int vIdx = edgeIdx - numH;
        int r = vIdx / (cols + 1);
        int c = vIdx % (cols + 1);
        dotA = r * (cols + 1) + c;
        dotB = dotA + (cols + 1);
    }
    
    // Check if either endpoint dot has at least one line connected
    int dEdges[4];
    for (int d = 0; d < 2; d++) {
        int dot = (d == 0) ? dotA : dotB;
        int dr = dot / (cols + 1);
        int dc = dot % (cols + 1);
        getDotEdges(dr, dc, dEdges);
        for (int j = 0; j < 4; j++) {
            if (dEdges[j] != numEdges && dEdges[j] != edgeIdx && edgeStates[dEdges[j]] == 1) {
                return true;
            }
        }
    }
    return false;
}

// Mode 1: Loop detection only, from line endpoints (Difficulty 7 = DIFF_GLOBAL_3)
int applyLightweightLookahead_LoopOnly() {
    bool changed = false;
    for (int i = 0; i < numEdges; i++) {
        if (edgeStates[i] != 0) continue;
        if (!isAdjacentToLine(i)) continue; // Only edges adjacent to existing lines
        
        if (!deductLightweight(i, 1, true)) {
            RECORD_AC3_TIME(153); // Loop Sim-Lookahead
            if (!setEdgeState(i, -1)) return -1;
            RECORD_AC3_TIME(-1);
            return 1;
        }
        if (edgeStates[i] != 0) continue;
        
        if (!deductLightweight(i, -1, true)) {
            RECORD_AC3_TIME(153);
            if (!setEdgeState(i, 1)) return -1;
            RECORD_AC3_TIME(-1);
            return 1;
        }
    }
    return changed ? 1 : 0;
}

// Mode 2: Loop + contradiction detection, from line endpoints (Difficulty 8 = DIFF_EXTREME)
int applyLightweightLookahead_Endpoint() {
    bool changed = false;
    for (int i = 0; i < numEdges; i++) {
        if (edgeStates[i] != 0) continue;
        if (!isAdjacentToLine(i)) continue; // Only edges adjacent to existing lines
        
        if (!deductLightweight(i, 1, false)) {
            RECORD_AC3_TIME(154); // Contradiction Sim-Lookahead
            if (!setEdgeState(i, -1)) return -1;
            RECORD_AC3_TIME(-1);
            return 1;
        }
        if (edgeStates[i] != 0) continue;
        
        if (!deductLightweight(i, -1, false)) {
            RECORD_AC3_TIME(154);
            if (!setEdgeState(i, 1)) return -1;
            RECORD_AC3_TIME(-1);
            return 1;
        }
    }
    return changed ? 1 : 0;
}

static inline bool isEdgeSimActive(int edgeIdx) {
    if (edgeIdx < numH) {
        int r = edgeIdx / cols;
        int c = edgeIdx % cols;
        if (r > 0 && clues[(r - 1) * cols + c] != -1) return true;
        if (r < rows && clues[r * cols + c] != -1) return true;
    } else {
        int vIdx = edgeIdx - numH;
        int r = vIdx / (cols + 1);
        int c = vIdx % (cols + 1);
        if (c > 0 && clues[r * cols + (c - 1)] != -1) return true;
        if (c < cols && clues[r * cols + c] != -1) return true;
    }
    int dotA, dotB;
    if (edgeIdx < numH) {
        int r = edgeIdx / cols;
        int c = edgeIdx % cols;
        dotA = r * (cols + 1) + c;
        dotB = dotA + 1;
    } else {
        int vIdx = edgeIdx - numH;
        int r = vIdx / (cols + 1);
        int c = vIdx % (cols + 1);
        dotA = r * (cols + 1) + c;
        dotB = dotA + (cols + 1);
    }
    int dEdges[4];
    for (int d = 0; d < 2; d++) {
        int dot = (d == 0) ? dotA : dotB;
        int dr = dot / (cols + 1);
        int dc = dot % (cols + 1);
        getDotEdges(dr, dc, dEdges);
        int undecided = 0;
        for (int j = 0; j < 4; j++) {
            int de = dEdges[j];
            if (de >= 0 && de < numEdges) {
                if (edgeStates[de] == 1) return true;
                if (edgeStates[de] == 0) undecided++;
            }
        }
        if (undecided <= 2) return true;
    }
    return false;
}

// Mode 3: Full sim-lookahead on all undecided edges (Difficulty 9 = DIFF_GLOBAL_4)
int applyLightweightLookahead_Full() {
    bool changed = false;
    for (int i = 0; i < numEdges; i++) {
        if (edgeStates[i] != 0) continue;
        if (!isEdgeSimActive(i)) continue;
        
        if (!deductLightweight(i, 1, false)) {
            RECORD_AC3_TIME(155); // Full Sim-Lookahead
            if (!setEdgeState(i, -1)) return -1;
            RECORD_AC3_TIME(-1);
            return 1;
        }
        if (edgeStates[i] != 0) continue;
        
        if (!deductLightweight(i, -1, false)) {
            RECORD_AC3_TIME(155);
            if (!setEdgeState(i, 1)) return -1;
            RECORD_AC3_TIME(-1);
            return 1;
        }
    }
    return changed ? 1 : 0;
}

// TRACE PREMATURE LOOPS (WASM optimized BFS cycle tracer)
bool preventsPrematureLoops() {
    memset(adjCount, 0, sizeof(adjCount));
    int totalDrawn = 0;

    for (int r = 0; r <= rows; r++) {
        for (int c = 0; c <= cols; c++) {
            int dotId = r * (cols + 1) + c;
            
            if (c < cols) {
                int hIdx = r * cols + c;
                if (edgeStates[hIdx] == 1) {
                    int neighborId = dotId + 1;
                    adj[dotId][adjCount[dotId]++] = neighborId;
                    adj[neighborId][adjCount[neighborId]++] = dotId;
                    totalDrawn++;
                }
            }
            if (r < rows) {
                int vIdx = numH + r * (cols + 1) + c;
                if (edgeStates[vIdx] == 1) {
                    int neighborId = dotId + (cols + 1);
                    adj[dotId][adjCount[dotId]++] = neighborId;
                    adj[neighborId][adjCount[neighborId]++] = dotId;
                    totalDrawn++;
                }
            }
        }
    }

    totalDrawn /= 2;
    if (totalDrawn == 0) return true;

    memset(visitedDots, 0, sizeof(visitedDots));
    int loopsCount = 0;
    int loopDotCount = 0;
    int visitedCount = 0;

    for (int i = 0; i < numDots; i++) {
        if (adjCount[i] > 0 && !visitedDots[i]) {
            int curr = i;
            int prev = -1;
            bool isLoop = true;
            int componentSize = 0;

            while (true) {
                visitedDots[curr] = true;
                visitedCount++;
                componentSize++;

                int next = -1;
                for (int j = 0; j < adjCount[curr]; j++) {
                    int n = adj[curr][j];
                    if (n != prev) {
                        next = n;
                        break;
                    }
                }

                if (next == -1) {
                    isLoop = false;
                    break;
                }

                if (visitedDots[next]) {
                    if (next != i) {
                        isLoop = false;
                    }
                    break;
                }

                prev = curr;
                curr = next;
            }

            if (isLoop && componentSize > 2) {
                loopsCount++;
                loopDotCount += componentSize;
            }
        }
    }

    if (loopsCount > 0) {
        if (loopsCount > 1 || loopDotCount < visitedCount) {
            return false; // Multiple loops or disconnected paths
        }

        // Single closed loop, verify if any undecided edges exist
        bool hasUndecided = false;
        for (int i = 0; i < numEdges; i++) {
            if (edgeStates[i] == 0) {
                hasUndecided = true;
                break;
            }
        }

        // Allow normal backtracking exploration to proceed to leaf nodes.
    }

    return true;
}

// AC-3 Stack Utility to reset state on backtrack rollback
static inline void clearStacks() {
    cellStackTop = 0;
    memset(cellInStack, 0, sizeof(cellInStack));
    
    dotStackTop = 0;
    memset(dotInStack, 0, sizeof(dotInStack));
}

static inline int getSafeEdgeState(int idx) {
    return idx == -1 ? -1 : edgeStates[idx];
}

static inline uint8_t cpEdgePairMask(int8_t sV, int8_t sH) {
    uint8_t m = 0xF;
    if (sV == -1) m &= 0x5;
    else if (sV == 1) m &= 0xA;
    if (sH == -1) m &= 0x3;
    else if (sH == 1) m &= 0xC;
    return m;
}

static inline void cpPushCornerNeighbors(int vr, int vc, int q) {
    pushDot(vr, vc);
    if (q == 0) { if (vr > 0 && vc > 0 && clues[(vr - 1) * cols + (vc - 1)] != -1) pushCell(vr - 1, vc - 1); }
    else if (q == 1) { if (vr > 0 && vc < cols && clues[(vr - 1) * cols + vc] != -1) pushCell(vr - 1, vc); }
    else if (q == 2) { if (vr < rows && vc > 0 && clues[vr * cols + (vc - 1)] != -1) pushCell(vr, vc - 1); }
    else { if (vr < rows && vc < cols && clues[vr * cols + vc] != -1) pushCell(vr, vc); }
}

static inline int cpRuleIdForHop(int hop) {
    if (hop <= 2) return 111;
    if (hop <= 4) return 121;
    return 131;
}

static inline bool cpProcessCell(int r, int c, int clue, int maxHop, int baseRuleId) {
    int eT = r * cols + c;
    int eR = numH + r * (cols + 1) + (c + 1);
    int eB = (r + 1) * cols + c;
    int eL = numH + r * (cols + 1) + c;

    if (ac3_current_difficulty_limit >= DIFF_HARD && IS_RULE_ENABLED(130)) {
        if (edgeStates[eT] != 0 && !eqPropagateEdge(eT, edgeStates[eT])) return false;
        if (edgeStates[eR] != 0 && !eqPropagateEdge(eR, edgeStates[eR])) return false;
        if (edgeStates[eB] != 0 && !eqPropagateEdge(eB, edgeStates[eB])) return false;
        if (edgeStates[eL] != 0 && !eqPropagateEdge(eL, edgeStates[eL])) return false;
    }

    int8_t sT = edgeStates[eT];
    int8_t sR = edgeStates[eR];
    int8_t sB = edgeStates[eB];
    int8_t sL = edgeStates[eL];

    int cVr[4] = { r, r, r + 1, r + 1 };
    int cVc[4] = { c, c + 1, c, c + 1 };
    int cQ[4]  = { 3, 2, 1, 0 }; // TL=SE, TR=SW, BL=NE, BR=NW
    int cIdx[4] = {
        (cVr[0] * (cols + 1) + cVc[0]) * 4 + 3,
        (cVr[1] * (cols + 1) + cVc[1]) * 4 + 2,
        (cVr[2] * (cols + 1) + cVc[2]) * 4 + 1,
        (cVr[3] * (cols + 1) + cVc[3]) * 4 + 0
    };
    uint8_t ePM[4] = {
        cpEdgePairMask(sL, sT),
        cpEdgePairMask(sR, sT),
        cpEdgePairMask(sL, sB),
        cpEdgePairMask(sR, sB)
    };

    uint16_t valid = CP_CELL_CLUE_MASK[clue] &
                     CP_EDGE_MASK[0][sT + 1] &
                     CP_EDGE_MASK[1][sR + 1] &
                     CP_EDGE_MASK[2][sB + 1] &
                     CP_EDGE_MASK[3][sL + 1];

    int srcHop = 0;
    for (int i = 0; i < 4; i++) {
        uint8_t curM = cpCornerMasks[cIdx[i]];
        if (curM != 0xF && curM != ePM[i] && cpCornerHops[cIdx[i]] < maxHop) {
            valid &= CP_CELL_CORNER_MASK[i][curM];
            if (cpCornerHops[cIdx[i]] > srcHop) srcHop = cpCornerHops[cIdx[i]];
        }
    }
    if (valid == 0) return false;

    int edges[4] = { eT, eR, eB, eL };
    int8_t est[4] = { sT, sR, sB, sL };
    bool usedEq = false;
    if (ac3_current_difficulty_limit >= DIFF_HARD && IS_RULE_ENABLED(130)) {
        int eqR[4];
        uint8_t eqD[4];
        for (int i = 0; i < 4; i++) {
            if (est[i] == 0) eqR[i] = eqFind(edges[i], &eqD[i]);
            else eqR[i] = -1;
        }
        for (int k = 0; k < 6; k++) {
            int a = CP_PAIR_A[k], b = CP_PAIR_B[k];
            if (eqR[a] != -1 && eqR[a] == eqR[b]) {
                uint16_t prevValid = valid;
                valid &= CP_PAIR_EQ_MASK[k][eqD[a] ^ eqD[b]];
                if (valid != prevValid) usedEq = true;
            }
        }
        if (valid == 0) return false;
    }

    uint32_t out = CP_CELL_OUT_LO[valid & 0xFF] | CP_CELL_OUT_HI[valid >> 8];

    int edgeRule = usedEq ? 130 : cpRuleIdForHop(srcHop);
    for (int i = 0; i < 4; i++) {
        if (est[i] == 0) {
            uint32_t u = (out >> (i * 2)) & 0x3u;
            if (u == 1 || u == 2) {
                if (ac3_current_rule_id != edgeRule) RECORD_AC3_TIME(edgeRule);
                if (!setEdgeState(edges[i], (u == 2) ? 1 : -1)) return false;
            }
        }
    }
    if (ac3_current_rule_id != baseRuleId) RECORD_AC3_TIME(baseRuleId);

    sT = edgeStates[eT]; sR = edgeStates[eR]; sB = edgeStates[eB]; sL = edgeStates[eL];
    ePM[0] = cpEdgePairMask(sL, sT);
    ePM[1] = cpEdgePairMask(sR, sT);
    ePM[2] = cpEdgePairMask(sL, sB);
    ePM[3] = cpEdgePairMask(sR, sB);

    for (int i = 0; i < 4; i++) {
        uint8_t m = (uint8_t)((out >> (8 + i * 4)) & 0xFu);
        uint8_t newM = cpCornerMasks[cIdx[i]] & m;
        if (newM == 0) return false;
        uint8_t newHop = (newM == ePM[i]) ? 0 : (uint8_t)((srcHop < 254) ? (srcHop + 1) : 254);
        if (newM != cpCornerMasks[cIdx[i]] || newHop < cpCornerHops[cIdx[i]]) {
            cpCornerMasks[cIdx[i]] = newM;
            cpCornerHops[cIdx[i]] = newHop;
            cpPushCornerNeighbors(cVr[i], cVc[i], cQ[i]);
        }
    }

    if (ac3_current_difficulty_limit >= DIFF_HARD && IS_RULE_ENABLED(130)) {
        for (int k = 0; k < 6; k++) {
            int a = CP_PAIR_A[k], b = CP_PAIR_B[k];
            if (edgeStates[edges[a]] == 0 && edgeStates[edges[b]] == 0) {
                if ((valid & ~CP_PAIR_EQ_MASK[k][0]) == 0) {
                    if (!eqUnite(edges[a], edges[b], 0)) return false;
                } else if ((valid & ~CP_PAIR_EQ_MASK[k][1]) == 0) {
                    if (!eqUnite(edges[a], edges[b], 1)) return false;
                }
            }
        }
    }
    return true;
}

static inline bool cpProcessDot(int vr, int vc, int maxHop, int baseRuleId) {
    int eU = (vr > 0)    ? (numH + (vr - 1) * (cols + 1) + vc) : numEdges;
    int eD = (vr < rows) ? (numH + vr * (cols + 1) + vc)       : numEdges;
    int eL = (vc > 0)    ? (vr * cols + (vc - 1))              : numEdges;
    int eR = (vc < cols) ? (vr * cols + vc)                    : numEdges;

    if (ac3_current_difficulty_limit >= DIFF_HARD && IS_RULE_ENABLED(130)) {
        if (eU != numEdges && edgeStates[eU] != 0 && !eqPropagateEdge(eU, edgeStates[eU])) return false;
        if (eD != numEdges && edgeStates[eD] != 0 && !eqPropagateEdge(eD, edgeStates[eD])) return false;
        if (eL != numEdges && edgeStates[eL] != 0 && !eqPropagateEdge(eL, edgeStates[eL])) return false;
        if (eR != numEdges && edgeStates[eR] != 0 && !eqPropagateEdge(eR, edgeStates[eR])) return false;
    }

    int8_t sU = edgeStates[eU];
    int8_t sD = edgeStates[eD];
    int8_t sL = edgeStates[eL];
    int8_t sR = edgeStates[eR];

    int baseIdx = (vr * (cols + 1) + vc) * 4;
    uint8_t ePM[4] = {
        cpEdgePairMask(sU, sL),
        cpEdgePairMask(sU, sR),
        cpEdgePairMask(sD, sL),
        cpEdgePairMask(sD, sR)
    };

    uint16_t valid = CP_VERT_VALID_MASK &
                     CP_EDGE_MASK[0][sU + 1] &
                     CP_EDGE_MASK[1][sD + 1] &
                     CP_EDGE_MASK[2][sL + 1] &
                     CP_EDGE_MASK[3][sR + 1];

    int srcHop = 0;
    for (int q = 0; q < 4; q++) {
        uint8_t curM = cpCornerMasks[baseIdx + q];
        if (curM != 0xF && curM != ePM[q] && cpCornerHops[baseIdx + q] < maxHop) {
            valid &= CP_VERT_CORNER_MASK[q][curM];
            if (cpCornerHops[baseIdx + q] > srcHop) srcHop = cpCornerHops[baseIdx + q];
        }
    }
    if (valid == 0) return false;

    int edges[4] = { eU, eD, eL, eR };
    bool usedEq = false;
    if (ac3_current_difficulty_limit >= DIFF_HARD && IS_RULE_ENABLED(130)) {
        int eqR[4];
        uint8_t eqD[4];
        for (int i = 0; i < 4; i++) {
            int e = edges[i];
            if (e != numEdges && edgeStates[e] == 0) eqR[i] = eqFind(e, &eqD[i]);
            else eqR[i] = -1;
        }
        for (int k = 0; k < 6; k++) {
            int a = CP_PAIR_A[k], b = CP_PAIR_B[k];
            if (eqR[a] != -1 && eqR[a] == eqR[b]) {
                uint16_t prevValid = valid;
                valid &= CP_PAIR_EQ_MASK[k][eqD[a] ^ eqD[b]];
                if (valid != prevValid) usedEq = true;
            }
        }
        if (valid == 0) return false;
    }

    uint32_t out = CP_VERT_OUT_LO[valid & 0xFF] | CP_VERT_OUT_HI[valid >> 8];

    int edgeRule = usedEq ? 130 : cpRuleIdForHop(srcHop);
    for (int i = 0; i < 4; i++) {
        int e = edges[i];
        if (e != numEdges && edgeStates[e] == 0) {
            uint32_t u = (out >> (i * 2)) & 0x3u;
            if (u == 1 || u == 2) {
                if (ac3_current_rule_id != edgeRule) RECORD_AC3_TIME(edgeRule);
                if (!setEdgeState(e, (u == 2) ? 1 : -1)) return false;
            }
        }
    }
    if (ac3_current_rule_id != baseRuleId) RECORD_AC3_TIME(baseRuleId);

    sU = edgeStates[eU]; sD = edgeStates[eD]; sL = edgeStates[eL]; sR = edgeStates[eR];
    ePM[0] = cpEdgePairMask(sU, sL);
    ePM[1] = cpEdgePairMask(sU, sR);
    ePM[2] = cpEdgePairMask(sD, sL);
    ePM[3] = cpEdgePairMask(sD, sR);

    for (int q = 0; q < 4; q++) {
        uint8_t m = (uint8_t)((out >> (8 + q * 4)) & 0xFu);
        uint8_t newM = cpCornerMasks[baseIdx + q] & m;
        if (newM == 0) return false;
        uint8_t newHop = (newM == ePM[q]) ? 0 : (uint8_t)((srcHop < 254) ? (srcHop + 1) : 254);
        if (newM != cpCornerMasks[baseIdx + q] || newHop < cpCornerHops[baseIdx + q]) {
            cpCornerMasks[baseIdx + q] = newM;
            cpCornerHops[baseIdx + q] = newHop;
            cpPushCornerNeighbors(vr, vc, q);
        }
    }

    if (ac3_current_difficulty_limit >= DIFF_HARD && IS_RULE_ENABLED(130)) {
        for (int k = 0; k < 6; k++) {
            int a = CP_PAIR_A[k], b = CP_PAIR_B[k];
            if (edges[a] != numEdges && edges[b] != numEdges &&
                edgeStates[edges[a]] == 0 && edgeStates[edges[b]] == 0) {
                if ((valid & ~CP_PAIR_EQ_MASK[k][0]) == 0) {
                    if (!eqUnite(edges[a], edges[b], 0)) return false;
                } else if ((valid & ~CP_PAIR_EQ_MASK[k][1]) == 0) {
                    if (!eqUnite(edges[a], edges[b], 1)) return false;
                }
            }
        }
    }
    return true;
}

static void initGlobalGF2() {
    global_gf2_num_eqs = 0;
    global_gf2_num_vars = numEdges;
    global_gf2_words = (numEdges + 63) / 64;
    
    memset(global_gf2_matrix, 0, sizeof(global_gf2_matrix));
    memset(global_gf2_constants, 0, sizeof(global_gf2_constants));
    memset(global_gf2_pivot, -1, sizeof(global_gf2_pivot));
    
    // 1. Clue parity equations (substitute already decided edges directly)
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            int clue = clues[r * cols + c];
            if (clue == -1) continue;
            
            int edges[4];
            getCellEdges(r, c, edges);
            int eq_idx = global_gf2_num_eqs;
            uint8_t rhs = clue % 2;
            bool has_undecided = false;
            for (int i = 0; i < 4; i++) {
                int e = edges[i];
                if (edgeStates[e] == 0) {
                    global_gf2_matrix[eq_idx][e / 64] |= (1ULL << (e % 64));
                    has_undecided = true;
                } else if (edgeStates[e] == 1) {
                    rhs ^= 1;
                }
            }
            if (has_undecided || rhs != 0) {
                global_gf2_constants[eq_idx] = rhs;
                global_gf2_num_eqs++;
            }
        }
    }
    
    // 2. Dot parity equations (substitute already decided edges directly)
    for (int r = 0; r <= rows; r++) {
        for (int c = 0; c <= cols; c++) {
            int edges[4];
            int count = getDotEdges(r, c, edges);
            int eq_idx = global_gf2_num_eqs;
            uint8_t rhs = 0;
            bool has_undecided = false;
            for (int i = 0; i < count; i++) {
                int e = edges[i];
                if (e < 0 || e >= numEdges) continue;
                if (edgeStates[e] == 0) {
                    global_gf2_matrix[eq_idx][e / 64] |= (1ULL << (e % 64));
                    has_undecided = true;
                } else if (edgeStates[e] == 1) {
                    rhs ^= 1;
                }
            }
            if (has_undecided || rhs != 0) {
                global_gf2_constants[eq_idx] = rhs;
                global_gf2_num_eqs++;
            }
        }
    }
    
    // 3. Gaussian Elimination to RREF (only over undecided edge columns)
    int pivot_row = 0;
    for (int c = 0; c < global_gf2_num_vars && pivot_row < global_gf2_num_eqs; c++) {
        if (edgeStates[c] != 0) continue;
        int best_r = -1;
        for (int r = pivot_row; r < global_gf2_num_eqs; r++) {
            if (global_gf2_matrix[r][c / 64] & (1ULL << (c % 64))) {
                best_r = r;
                break;
            }
        }
        
        if (best_r == -1) continue;
        
        if (best_r != pivot_row) {
            for (int w = 0; w < global_gf2_words; w++) {
                uint64_t tmp = global_gf2_matrix[pivot_row][w];
                global_gf2_matrix[pivot_row][w] = global_gf2_matrix[best_r][w];
                global_gf2_matrix[best_r][w] = tmp;
            }
            uint8_t tmp_c = global_gf2_constants[pivot_row];
            global_gf2_constants[pivot_row] = global_gf2_constants[best_r];
            global_gf2_constants[best_r] = tmp_c;
        }
        
        global_gf2_pivot[pivot_row] = c;
        
        for (int r = 0; r < global_gf2_num_eqs; r++) {
            if (r != pivot_row) {
                if (global_gf2_matrix[r][c / 64] & (1ULL << (c % 64))) {
                    for (int w = 0; w < global_gf2_words; w++) {
                        global_gf2_matrix[r][w] ^= global_gf2_matrix[pivot_row][w];
                    }
                    global_gf2_constants[r] ^= global_gf2_constants[pivot_row];
                }
            }
        }
        pivot_row++;
    }
    
    gf2_queue_head = 0;
    gf2_queue_tail = 0;
}

static bool updateGlobalGF2(int e, int val) {
    bool row_modified[MAX_GF2_EQS] = {false};
    
    for (int r = 0; r < global_gf2_num_eqs; r++) {
        if (global_gf2_matrix[r][e / 64] & (1ULL << (e % 64))) {
            global_gf2_matrix[r][e / 64] &= ~(1ULL << (e % 64));
            global_gf2_constants[r] ^= val;
            row_modified[r] = true;
            
            if (global_gf2_pivot[r] == e) {
                int new_pivot = -1;
                for (int w = 0; w < global_gf2_words; w++) {
                    if (global_gf2_matrix[r][w] != 0) {
                        new_pivot = w * 64 + __builtin_ctzll(global_gf2_matrix[r][w]);
                        break;
                    }
                }
                global_gf2_pivot[r] = new_pivot;
                
                if (new_pivot != -1) {
                    for (int i = 0; i < global_gf2_num_eqs; i++) {
                        if (i != r && (global_gf2_matrix[i][new_pivot / 64] & (1ULL << (new_pivot % 64)))) {
                            for (int w = 0; w < global_gf2_words; w++) {
                                global_gf2_matrix[i][w] ^= global_gf2_matrix[r][w];
                            }
                            global_gf2_constants[i] ^= global_gf2_constants[r];
                            row_modified[i] = true;
                        }
                    }
                } else {
                    if (global_gf2_constants[r] != 0) {
                        return false;
                    }
                }
            }
        }
    }
    
    for (int r = 0; r < global_gf2_num_eqs; r++) {
        if (row_modified[r] && global_gf2_pivot[r] != -1) {
            int popcount = 0;
            for (int w = 0; w < global_gf2_words; w++) {
                popcount += __builtin_popcountll(global_gf2_matrix[r][w]);
            }
            if (popcount == 1) {
                int p = global_gf2_pivot[r];
                int state = (global_gf2_constants[r] == 1) ? 1 : -1;
                if (edgeStates[p] == 0) {
                    if (!setEdgeState(p, state)) return false;
                } else if (edgeStates[p] != state) {
                    return false;
                }
            } else if (popcount == 0) {
                if (global_gf2_constants[r] != 0) return false;
                global_gf2_pivot[r] = -1;
            }
        }
    }
    return true;
}

static bool batchUpdateGlobalGF2() {
    bool just_initialized = false;
    if (!gf2_initialized) {
        initGlobalGF2();
        gf2_initialized = true;
        just_initialized = true;
    } else if (gf2_queue_head == gf2_queue_tail) {
        return true;
    }
    
    bool row_modified[MAX_GF2_EQS] = {false};
    
    if (!just_initialized) {
        // 1. 全てのエッジを一括して行列から消去する
        while (gf2_queue_head < gf2_queue_tail) {
            int e = gf2_update_queue[gf2_queue_head++];
            int val = (edgeStates[e] == 1) ? 1 : 0;
            
            for (int r = 0; r < global_gf2_num_eqs; r++) {
                if (global_gf2_matrix[r][e / 64] & (1ULL << (e % 64))) {
                    global_gf2_matrix[r][e / 64] &= ~(1ULL << (e % 64));
                    global_gf2_constants[r] ^= val;
                    row_modified[r] = true;
                    
                    if (global_gf2_pivot[r] == e) {
                        global_gf2_pivot[r] = -1; // ピボットを喪失
                    }
                }
            }
        }
        
        // 2. ピボットを失った行の再ピボット選択と掃き出し
        for (int r = 0; r < global_gf2_num_eqs; r++) {
            if (global_gf2_pivot[r] == -1 && row_modified[r]) {
                int new_pivot = -1;
                for (int w = 0; w < global_gf2_words; w++) {
                    if (global_gf2_matrix[r][w] != 0) {
                        new_pivot = w * 64 + __builtin_ctzll(global_gf2_matrix[r][w]);
                        break;
                    }
                }
                global_gf2_pivot[r] = new_pivot;
                
                if (new_pivot != -1) {
                    for (int i = 0; i < global_gf2_num_eqs; i++) {
                        if (i != r && (global_gf2_matrix[i][new_pivot / 64] & (1ULL << (new_pivot % 64)))) {
                            for (int w = 0; w < global_gf2_words; w++) {
                                global_gf2_matrix[i][w] ^= global_gf2_matrix[r][w];
                            }
                            global_gf2_constants[i] ^= global_gf2_constants[r];
                            row_modified[i] = true; // 他の行も更新された
                        }
                    }
                } else {
                    if (global_gf2_constants[r] != 0) {
                        return false; // 矛盾発生
                    }
                }
            }
        }
    }
    
    // 3. 値が確定できる変数を探す
    for (int r = 0; r < global_gf2_num_eqs; r++) {
        if (just_initialized || row_modified[r]) {
            if (global_gf2_pivot[r] == -1) {
                if (global_gf2_constants[r] != 0) return false;
                continue;
            }
            int popcount = 0;
            for (int w = 0; w < global_gf2_words; w++) {
                popcount += __builtin_popcountll(global_gf2_matrix[r][w]);
            }
            if (popcount == 1) {
                int p = global_gf2_pivot[r];
                int state = (global_gf2_constants[r] == 1) ? 1 : -1;
                if (edgeStates[p] == 0) {
                    if (!setEdgeState(p, state)) return false;
                    return true;
                } else if (edgeStates[p] != state) {
                    return false;
                }
            } else if (popcount == 0) {
                if (global_gf2_constants[r] != 0) return false;
                global_gf2_pivot[r] = -1;
            }
        }
    }
    return true;
}

#include "lut_module.h"

EMSCRIPTEN_KEEPALIVE
bool applyStaticRules_internal() {
    dsuInitFromCurrent();
    clearStacks();
    cpReset();
    
    gf2_initialized = false;
    gf2_queue_head = 0;
    gf2_queue_tail = 0;

    dbgSource = "static_rules";

    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            int clue = clues[r * cols + c];
            if (clue == -1) continue;
            
            // Rule 1: Clue 0 (All edges are crosses)
            if (clue == 0) {
                RECORD_AC3_TIME(104);
                if (!setEdgeState(getHEdgeIndex(r, c), -1)) return false;
                if (!setEdgeState(getVEdgeIndex(r, c), -1)) return false;
                if (!setEdgeState(getHEdgeIndex(r + 1, c), -1)) return false;
                if (!setEdgeState(getVEdgeIndex(r, c + 1), -1)) return false;
            }
            
            // Rule 2.1: Orthogonally Adjacent 3-3 Cells (requires single-loop constraint)
            if (clue == 3) {
                RECORD_AC3_TIME(113);
                if (c + 1 < cols && clues[r * cols + (c + 1)] == 3) {
                    int shared = getVEdgeIndex(r, c + 1);
                    int outerL = getVEdgeIndex(r, c);
                    int outerR = getVEdgeIndex(r, c + 2);
                    if (!setEdgeState(shared, 1)) return false;
                    if (!setEdgeState(outerL, 1)) return false;
                    if (!setEdgeState(outerR, 1)) return false;
                    
                    int above = getVEdgeIndex(r - 1, c + 1);
                    int below = getVEdgeIndex(r + 1, c + 1);
                    if (above != -1 && !setEdgeState(above, -1)) return false;
                    if (below != -1 && !setEdgeState(below, -1)) return false;
                }
                if (r + 1 < rows && clues[(r + 1) * cols + c] == 3) {
                    int shared = getHEdgeIndex(r + 1, c);
                    int outerT = getHEdgeIndex(r, c);
                    int outerB = getHEdgeIndex(r + 2, c);
                    if (!setEdgeState(shared, 1)) return false;
                    if (!setEdgeState(outerT, 1)) return false;
                    if (!setEdgeState(outerB, 1)) return false;
                    
                    int leftwards = getHEdgeIndex(r + 1, c - 1);
                    int rightwards = getHEdgeIndex(r + 1, c + 1);
                    if (leftwards != -1 && !setEdgeState(leftwards, -1)) return false;
                    if (rightwards != -1 && !setEdgeState(rightwards, -1)) return false;
                }
            }
        }
    }

    // Seed corner-pair / local propagation for all numbered cells and grid boundary dots
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            if (clues[r * cols + c] != -1) pushCell(r, c);
        }
    }
    for (int r = 0; r <= rows; r++) {
        for (int c = 0; c <= cols; c++) {
            if (r == 0 || r == rows || c == 0 || c == cols) pushDot(r, c);
        }
    }

    int afterStatic = 0;
    for(int i=0; i<numEdges; i++) if(edgeStates[i] != 0) afterStatic++;
    extern int staticRuleEdgesTotal;
    staticRuleEdgesTotal += afterStatic;

    extern bool restrictLogicToLocal;
    return true;
}

EMSCRIPTEN_KEEPALIVE
bool applyStaticRules() {
    double t0 = emscripten_get_now();
    bool res = applyStaticRules_internal();
    perf_static += emscripten_get_now() - t0;
    return res;
}

static inline void colorDsuInit(int n) {
    for (int i = 0; i < n; i++) {
        colorDsuParent[i] = i;
        colorDsuRank[i] = 0;
    }
}

static inline int colorDsuFind(int i) {
    int root = i;
    while (root != colorDsuParent[root]) {
        root = colorDsuParent[root];
    }
    int curr = i;
    while (curr != root) {
        int nxt = colorDsuParent[curr];
        colorDsuParent[curr] = root;
        curr = nxt;
    }
    return root;
}

static inline void colorDsuUnion(int u, int v) {
    int rootU = colorDsuFind(u);
    int rootV = colorDsuFind(v);
    if (rootU != rootV) {
        if (colorDsuRank[rootU] < colorDsuRank[rootV]) {
            colorDsuParent[rootU] = rootV;
        } else if (colorDsuRank[rootU] > colorDsuRank[rootV]) {
            colorDsuParent[rootV] = rootU;
        } else {
            colorDsuParent[rootU] = rootV;
            colorDsuRank[rootV]++;
        }
    }
}

static bool applyInsideOutsideColoring() {
    int numCells = rows * cols;
    int outsideCell = numCells;
    int totalNodes = outsideCell + 1;
    
    // Bipartite DSU: node i is Color A, node i + totalNodes is Color B
    colorDsuInit(totalNodes * 2);
    
    // 1. Build relationships from edge states
    for (int e = 0; e < numEdges; e++) {
        if (edgeStates[e] == 0) continue;
        
        int cell1, cell2;
        if (e < numH) {
            int r = e / cols;
            int c = e % cols;
            cell1 = (r > 0) ? (r - 1) * cols + c : outsideCell;
            cell2 = (r < rows) ? r * cols + c : outsideCell;
        } else {
            int vIdx = e - numH;
            int r = vIdx / (cols + 1);
            int c = vIdx % (cols + 1);
            cell1 = (c > 0) ? r * cols + (c - 1) : outsideCell;
            cell2 = (c < cols) ? r * cols + c : outsideCell;
        }
        
        if (edgeStates[e] == -1) {
            // Cross -> Same color
            colorDsuUnion(cell1, cell2);
            colorDsuUnion(cell1 + totalNodes, cell2 + totalNodes);
        } else if (edgeStates[e] == 1) {
            // Line -> Different color
            colorDsuUnion(cell1, cell2 + totalNodes);
            colorDsuUnion(cell1 + totalNodes, cell2);
        }
        
        // Contradiction check
        if (colorDsuFind(cell1) == colorDsuFind(cell1 + totalNodes)) return false;
        if (colorDsuFind(cell2) == colorDsuFind(cell2 + totalNodes)) return false;
    }
    
    // 2. Resolve undecided edges
    for (int e = 0; e < numEdges; e++) {
        if (edgeStates[e] != 0) continue;
        
        int cell1, cell2;
        if (e < numH) {
            int r = e / cols;
            int c = e % cols;
            cell1 = (r > 0) ? (r - 1) * cols + c : outsideCell;
            cell2 = (r < rows) ? r * cols + c : outsideCell;
        } else {
            int vIdx = e - numH;
            int r = vIdx / (cols + 1);
            int c = vIdx % (cols + 1);
            cell1 = (c > 0) ? r * cols + (c - 1) : outsideCell;
            cell2 = (c < cols) ? r * cols + c : outsideCell;
        }
        
        if (colorDsuFind(cell1) == colorDsuFind(cell2)) {
            // Must be same color -> MUST be cross
            if (!setEdgeState(e, -1)) return false;
            return true; // Return early after 1 deduction
        } else if (colorDsuFind(cell1) == colorDsuFind(cell2 + totalNodes)) {
            // Must be different color -> MUST be line
            if (!setEdgeState(e, 1)) return false;
            return true; // Return early after 1 deduction
        }
    }
    
    return true;
}

static bool applyVirtualPathLogic() {
    bool changed = false;
    
    int forbiddenA[400];
    int forbiddenB[400];
    int forbiddenE1[400];
    int forbiddenE2[400];
    int forbiddenCount = 0;
    
    // forbiddenQuad: corner-blocked virtual path (clue 2, lines==0, corner external edges all ×)
    // Stores the 4 cell edges and the diagonal pair components
    int fqCompA[200];
    int fqCompB[200];
    int fqType[200]; // 1 for TL<->BR, 2 for TR<->BL
    int fqEdgeT[200];
    int fqEdgeB[200];
    int fqEdgeL[200];
    int fqEdgeR[200];
    int fqCount = 0;
    
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            int clue = clues[r * cols + c];
            if (clue == -1) continue;
            
            int edges[4];
            edges[0] = getHEdgeIndex(r, c);       // Top
            edges[1] = getHEdgeIndex(r + 1, c);   // Bottom
            edges[2] = getVEdgeIndex(r, c);       // Left
            edges[3] = getVEdgeIndex(r, c + 1);   // Right
            
            int lines = 0, crosses = 0;
            int undecided[4];
            int undecidedCount = 0;
            
            for (int i = 0; i < 4; i++) {
                if (edges[i] == -1) continue; 
                if (edgeStates[edges[i]] == 1) lines++;
                else if (edgeStates[edges[i]] == -1) crosses++;
                else undecided[undecidedCount++] = edges[i];
            }
            
            if (clue == 2 && lines == 0) {
                int dotTL = r * (cols + 1) + c;
                int dotTR = r * (cols + 1) + (c + 1);
                int dotBL = (r + 1) * (cols + 1) + c;
                int dotBR = (r + 1) * (cols + 1) + (c + 1);

                // Compute degrees for the 4 dots of cell (r, c)
                int degTL = 0, degTR = 0, degBL = 0, degBR = 0;
                int rH_start = r * (cols + 1);
                for (int e = 0; e < numEdges; e++) {
                    if (edgeStates[e] == 1) {
                        int u, v;
                        if (e < numH) { u = (e / cols) * (cols + 1) + (e % cols); v = u + 1; }
                        else { int vIdx = e - numH; u = (vIdx / (cols + 1)) * (cols + 1) + (vIdx % (cols + 1)); v = u + (cols + 1); }
                        if (u == dotTL || v == dotTL) degTL++;
                        if (u == dotTR || v == dotTR) degTR++;
                        if (u == dotBL || v == dotBL) degBL++;
                        if (u == dotBR || v == dotBR) degBR++;
                    }
                }

                // Diagonal Pair 1: TR & BL
                if (degTR == 1 && degBL == 1 && dsuFind(dotTR) == dsuFind(dotBL)) {
                    int eT = edges[0], eB = edges[1], eL = edges[2], eR = edges[3];
                    if (edgeStates[eL] == -1 || edgeStates[eB] == -1 || edgeStates[eR] == -1) {
                        int extBL_V = (r < rows - 1) ? getVEdgeIndex(r + 1, c) : -1;
                        int extBL_H = (c > 0) ? getHEdgeIndex(r + 1, c - 1) : -1;
                        if (extBL_H != -1 && edgeStates[extBL_H] == 1) {
                            if (extBL_V != -1) { if (!setEdgeState(extBL_V, -1)) return false; changed = true; }
                        }
                        if (extBL_V != -1 && edgeStates[extBL_V] == 1) {
                            if (extBL_H != -1) { if (!setEdgeState(extBL_H, -1)) return false; changed = true; }
                        }
                    }
                    if (edgeStates[eL] == -1 || edgeStates[eT] == -1 || edgeStates[eR] == -1) {
                        int extTR_V = (r > 0) ? getVEdgeIndex(r - 1, c + 1) : -1;
                        int extTR_H = (c < cols - 1) ? getHEdgeIndex(r, c + 1) : -1;
                        if (extTR_H != -1 && edgeStates[extTR_H] == 1) {
                            if (extTR_V != -1) { if (!setEdgeState(extTR_V, -1)) return false; changed = true; }
                        }
                        if (extTR_V != -1 && edgeStates[extTR_V] == 1) {
                            if (extTR_H != -1) { if (!setEdgeState(extTR_H, -1)) return false; changed = true; }
                        }
                    }
                }

                // Diagonal Pair 2: TL & BR
                if (degTL == 1 && degBR == 1 && dsuFind(dotTL) == dsuFind(dotBR)) {
                    int eT = edges[0], eB = edges[1], eL = edges[2], eR = edges[3];
                    if (edgeStates[eL] == -1 || edgeStates[eT] == -1 || edgeStates[eB] == -1) {
                        int extTL_V = (r > 0) ? getVEdgeIndex(r - 1, c) : -1;
                        int extTL_H = (c > 0) ? getHEdgeIndex(r, c - 1) : -1;
                        if (extTL_H != -1 && edgeStates[extTL_H] == 1) {
                            if (extTL_V != -1) { if (!setEdgeState(extTL_V, -1)) return false; changed = true; }
                        }
                        if (extTL_V != -1 && edgeStates[extTL_V] == 1) {
                            if (extTL_H != -1) { if (!setEdgeState(extTL_H, -1)) return false; changed = true; }
                        }
                    }
                    if (edgeStates[eR] == -1 || edgeStates[eB] == -1 || edgeStates[eT] == -1) {
                        int extBR_V = (r < rows - 1) ? getVEdgeIndex(r + 1, c + 1) : -1;
                        int extBR_H = (c < cols - 1) ? getHEdgeIndex(r + 1, c + 1) : -1;
                        if (extBR_H != -1 && edgeStates[extBR_H] == 1) {
                            if (extBR_V != -1) { if (!setEdgeState(extBR_V, -1)) return false; changed = true; }
                        }
                        if (extBR_V != -1 && edgeStates[extBR_V] == 1) {
                            if (extBR_H != -1) { if (!setEdgeState(extBR_H, -1)) return false; changed = true; }
                        }
                    }
                }
            }

            // === Corner-blocked virtual path for clue 2, lines == 0 ===
            // If both external edges at a corner are × (or boundary),
            // the cell forces a virtual path between the opposite diagonal corners.
            if (clue == 2 && lines == 0 && fqCount < 200) {
                int dotTL_vp = r * (cols + 1) + c;
                int dotTR_vp = r * (cols + 1) + (c + 1);
                int dotBL_vp = (r + 1) * (cols + 1) + c;
                int dotBR_vp = (r + 1) * (cols + 1) + (c + 1);
                int eT_vp = edges[0], eB_vp = edges[1], eL_vp = edges[2], eR_vp = edges[3];
                
                // Check if any cell edge is already × — if so, skip (not all 4 undecided)
                bool allUndecided = (edgeStates[eT_vp] == 0 && edgeStates[eB_vp] == 0 &&
                                     edgeStates[eL_vp] == 0 && edgeStates[eR_vp] == 0);
                // Also allow partially decided: even with some edges ×, the virtual path may still hold
                // But to be safe, require that the two edges forming each pattern are both undecided
                
                // For each corner, check if external edges are all blocked (× or boundary)
                // Corner BL: external edges = V(r+1,c) down, H(r+1,c-1) left
                // Corner TR: external edges = V(r-1,c+1) up, H(r,c+1) right  
                // Both create TL↔BR virtual path
                bool tlbrChecked = false;
                
                // BL corner check
                {
                    int ext1 = getVEdgeIndex(r + 1, c);     // down from BL
                    int ext2 = getHEdgeIndex(r + 1, c - 1); // left from BL
                    bool ext1_blocked = (ext1 == numEdges || edgeStates[ext1] == -1);
                    bool ext2_blocked = (ext2 == numEdges || edgeStates[ext2] == -1);
                    if (ext1_blocked && ext2_blocked) {
                        // BL corner blocked → forces Left+Bottom or Top+Right → TL↔BR virtual path
                        // Both pattern edges must be undecided for virtual path to exist
                        if (edgeStates[eL_vp] == 0 && edgeStates[eB_vp] == 0 &&
                            edgeStates[eT_vp] == 0 && edgeStates[eR_vp] == 0) {
                            int compTL = dsuFind(dotTL_vp);
                            int compBR = dsuFind(dotBR_vp);
                            if (compTL != compBR) {
                                fqCompA[fqCount] = compTL;
                                fqCompB[fqCount] = compBR;
                                fqEdgeT[fqCount] = eT_vp;
                                fqEdgeB[fqCount] = eB_vp;
                                fqEdgeL[fqCount] = eL_vp;
                                fqEdgeR[fqCount] = eR_vp;
                                fqType[fqCount] = 1; // TL<->BR
                                fqCount++;
                                tlbrChecked = true;
                            }
                        }
                    }
                }
                
                // TR corner check (same TL↔BR pair, skip if already registered)
                if (!tlbrChecked) {
                    int ext1 = getVEdgeIndex(r - 1, c + 1); // up from TR
                    int ext2 = getHEdgeIndex(r, c + 1);     // right from TR
                    bool ext1_blocked = (ext1 == numEdges || edgeStates[ext1] == -1);
                    bool ext2_blocked = (ext2 == numEdges || edgeStates[ext2] == -1);
                    if (ext1_blocked && ext2_blocked) {
                        if (edgeStates[eL_vp] == 0 && edgeStates[eB_vp] == 0 &&
                            edgeStates[eT_vp] == 0 && edgeStates[eR_vp] == 0) {
                            int compTL = dsuFind(dotTL_vp);
                            int compBR = dsuFind(dotBR_vp);
                            if (compTL != compBR) {
                                fqCompA[fqCount] = compTL;
                                fqCompB[fqCount] = compBR;
                                fqEdgeT[fqCount] = eT_vp;
                                fqEdgeB[fqCount] = eB_vp;
                                fqEdgeL[fqCount] = eL_vp;
                                fqEdgeR[fqCount] = eR_vp;
                                fqType[fqCount] = 1; // TL<->BR
                                fqCount++;
                            }
                        }
                    }
                }
                
                // TL corner check → TR↔BL virtual path
                bool trblChecked = false;
                {
                    int ext1 = getVEdgeIndex(r - 1, c);     // up from TL
                    int ext2 = getHEdgeIndex(r, c - 1);     // left from TL
                    bool ext1_blocked = (ext1 == numEdges || edgeStates[ext1] == -1);
                    bool ext2_blocked = (ext2 == numEdges || edgeStates[ext2] == -1);
                    if (ext1_blocked && ext2_blocked) {
                        if (edgeStates[eL_vp] == 0 && edgeStates[eB_vp] == 0 &&
                            edgeStates[eT_vp] == 0 && edgeStates[eR_vp] == 0) {
                            int compTR = dsuFind(dotTR_vp);
                            int compBL = dsuFind(dotBL_vp);
                            if (compTR != compBL) {
                                fqCompA[fqCount] = compTR;
                                fqCompB[fqCount] = compBL;
                                fqEdgeT[fqCount] = eT_vp;
                                fqEdgeB[fqCount] = eB_vp;
                                fqEdgeL[fqCount] = eL_vp;
                                fqEdgeR[fqCount] = eR_vp;
                                fqType[fqCount] = 2; // TR<->BL
                                fqCount++;
                                trblChecked = true;
                            }
                        }
                    }
                }
                
                // BR corner check (same TR↔BL pair, skip if already registered)
                if (!trblChecked) {
                    int ext1 = getVEdgeIndex(r + 1, c + 1); // down from BR
                    int ext2 = getHEdgeIndex(r + 1, c + 1); // right from BR
                    bool ext1_blocked = (ext1 == numEdges || edgeStates[ext1] == -1);
                    bool ext2_blocked = (ext2 == numEdges || edgeStates[ext2] == -1);
                    if (ext1_blocked && ext2_blocked) {
                        if (edgeStates[eL_vp] == 0 && edgeStates[eB_vp] == 0 &&
                            edgeStates[eT_vp] == 0 && edgeStates[eR_vp] == 0) {
                            int compTR = dsuFind(dotTR_vp);
                            int compBL = dsuFind(dotBL_vp);
                            if (compTR != compBL) {
                                fqCompA[fqCount] = compTR;
                                fqCompB[fqCount] = compBL;
                                fqEdgeT[fqCount] = eT_vp;
                                fqEdgeB[fqCount] = eB_vp;
                                fqEdgeL[fqCount] = eL_vp;
                                fqEdgeR[fqCount] = eR_vp;
                                fqType[fqCount] = 2; // TR<->BL
                                fqCount++;
                            }
                        }
                    }
                }
            }

            if (lines + 1 == clue && undecidedCount == 2) {
                int e1 = undecided[0];
                int e2 = undecided[1];
                
                int u1, v1, u2, v2;
                if (e1 < numH) {
                    u1 = (e1 / cols) * (cols + 1) + (e1 % cols); v1 = u1 + 1;
                } else {
                    int vIdx = e1 - numH;
                    u1 = (vIdx / (cols + 1)) * (cols + 1) + (vIdx % (cols + 1)); v1 = u1 + (cols + 1);
                }
                if (e2 < numH) {
                    u2 = (e2 / cols) * (cols + 1) + (e2 % cols); v2 = u2 + 1;
                } else {
                    int vIdx = e2 - numH;
                    u2 = (vIdx / (cols + 1)) * (cols + 1) + (vIdx % (cols + 1)); v2 = u2 + (cols + 1);
                }
                
                int shared_dot = -1, other1 = -1, other2 = -1;
                if (u1 == u2) { shared_dot = u1; other1 = v1; other2 = v2; }
                else if (u1 == v2) { shared_dot = u1; other1 = v1; other2 = u2; }
                else if (v1 == u2) { shared_dot = v1; other1 = u1; other2 = v2; }
                else if (v1 == v2) { shared_dot = v1; other1 = u1; other2 = u2; }
                
                if (shared_dot != -1) {
                    if (dsuFind(other1) == dsuFind(other2)) {
                        int compA = dsuFind(other1);
                        int compB = dsuFind(shared_dot);
                        if (compA == compB) {
                            return false; 
                        } else {
                            forbiddenA[forbiddenCount] = compA;
                            forbiddenB[forbiddenCount] = compB;
                            forbiddenE1[forbiddenCount] = e1;
                            forbiddenE2[forbiddenCount] = e2;
                            forbiddenCount++;
                        }
                    }
                }
            }
        }
    }
    
    if (forbiddenCount > 0) {
        for (int k = 0; k < numEdges; k++) {
            if (edgeStates[k] == 0) {
                int uk, vk;
                if (k < numH) {
                    uk = (k / cols) * (cols + 1) + (k % cols); vk = uk + 1;
                } else {
                    int vIdx = k - numH;
                    uk = (vIdx / (cols + 1)) * (cols + 1) + (vIdx % (cols + 1)); vk = uk + (cols + 1);
                }
                int compU = dsuFind(uk);
                int compV = dsuFind(vk);
                
                for (int i = 0; i < forbiddenCount; i++) {
                    if (k == forbiddenE1[i] || k == forbiddenE2[i]) continue;
                    
                    int fA = forbiddenA[i];
                    int fB = forbiddenB[i];
                    if ((compU == fA && compV == fB) || (compU == fB && compV == fA)) {
                        // Check if it's the valid final loop before banning
                        edgeStates[k] = 1;
                        edgeStates[forbiddenE1[i]] = 1;
                        edgeStates[forbiddenE2[i]] = -1;
                        bool solved1 = isSolved();
                        
                        edgeStates[forbiddenE1[i]] = -1;
                        edgeStates[forbiddenE2[i]] = 1;
                        bool solved2 = isSolved();
                        
                        edgeStates[k] = 0;
                        edgeStates[forbiddenE1[i]] = 0;
                        edgeStates[forbiddenE2[i]] = 0;
                        
                        if (!solved1 && !solved2) {
                            if (!setEdgeState(k, -1)) return false;
                            changed = true;
                        }
                    }
                }
            }
        }
    }
    
    // === Second pass for forbiddenQuad (corner-blocked virtual paths) ===
    if (fqCount > 0) {
        for (int k = 0; k < numEdges; k++) {
            if (edgeStates[k] == 0) {
                int uk, vk;
                if (k < numH) {
                    uk = (k / cols) * (cols + 1) + (k % cols); vk = uk + 1;
                } else {
                    int vIdx = k - numH;
                    uk = (vIdx / (cols + 1)) * (cols + 1) + (vIdx % (cols + 1)); vk = uk + (cols + 1);
                }
                int compU = dsuFind(uk);
                int compV = dsuFind(vk);
                
                for (int i = 0; i < fqCount; i++) {
                    // Skip if k is one of the cell's own edges
                    if (k == fqEdgeT[i] || k == fqEdgeB[i] || k == fqEdgeL[i] || k == fqEdgeR[i]) continue;
                    
                    int fA = fqCompA[i];
                    int fB = fqCompB[i];
                    if ((compU == fA && compV == fB) || (compU == fB && compV == fA)) {
                        // Edge k would connect the two virtually-connected components
                        // Test both cell configurations to verify it's not the final valid loop
                        bool solved1 = false;
                        bool solved2 = false;
                        
                        if (fqType[i] == 1) { // TL <-> BR virtual connection
                            // Pattern A: Left=1, Bottom=1, Top=-1, Right=-1
                            edgeStates[k] = 1;
                            edgeStates[fqEdgeL[i]] = 1;
                            edgeStates[fqEdgeB[i]] = 1;
                            edgeStates[fqEdgeT[i]] = -1;
                            edgeStates[fqEdgeR[i]] = -1;
                            solved1 = isSolved();
                            
                            // Pattern B: Top=1, Right=1, Left=-1, Bottom=-1
                            edgeStates[fqEdgeT[i]] = 1;
                            edgeStates[fqEdgeR[i]] = 1;
                            edgeStates[fqEdgeL[i]] = -1;
                            edgeStates[fqEdgeB[i]] = -1;
                            solved2 = isSolved();
                        } else { // TR <-> BL virtual connection
                            // Pattern C: Top=1, Left=1, Bottom=-1, Right=-1
                            edgeStates[k] = 1;
                            edgeStates[fqEdgeT[i]] = 1;
                            edgeStates[fqEdgeL[i]] = 1;
                            edgeStates[fqEdgeB[i]] = -1;
                            edgeStates[fqEdgeR[i]] = -1;
                            solved1 = isSolved();
                            
                            // Pattern D: Bottom=1, Right=1, Top=-1, Left=-1
                            edgeStates[k] = 1; // k should be 1
                            edgeStates[fqEdgeB[i]] = 1;
                            edgeStates[fqEdgeR[i]] = 1;
                            edgeStates[fqEdgeT[i]] = -1;
                            edgeStates[fqEdgeL[i]] = -1;
                            solved2 = isSolved();
                        }
                        
                        // Restore all states
                        edgeStates[k] = 0;
                        edgeStates[fqEdgeT[i]] = 0;
                        edgeStates[fqEdgeB[i]] = 0;
                        edgeStates[fqEdgeL[i]] = 0;
                        edgeStates[fqEdgeR[i]] = 0;
                        
                        if (!solved1 && !solved2) {
                            if (!setEdgeState(k, -1)) return false;
                            if (edgeStates[k] == -1) changed = true;
                        }
                    }
                }
            }
        }
    }
    
    if (changed) {
        for(int r=0; r<rows; r++) {
            for(int c=0; c<cols; c++) cellStack[cellStackTop++] = r * cols + c;
        }
        for(int r=0; r<=rows; r++) {
            for(int c=0; c<=cols; c++) dotStack[dotStackTop++] = r * (cols + 1) + c;
        }
    }
    return true;
}

static inline bool deductCutParity(const int* cutEdges, int cutSize) {
    int undecidedCount = 0;
    int undecidedIdx = -1;
    int lineCount = 0;
    for (int i = 0; i < cutSize; i++) {
        int e = cutEdges[i];
        if (e == -1) continue;
        if (edgeStates[e] == 1) {
            lineCount++;
        } else if (edgeStates[e] == 0) {
            undecidedCount++;
            undecidedIdx = e;
        }
    }
    
    if (undecidedCount == 1) {
        int target = (lineCount % 2 == 1) ? 1 : -1;
        if (!setEdgeState(undecidedIdx, target)) {
            return false;
        }
    } else if (undecidedCount == 0) {
        if (lineCount % 2 != 0) {
            return false;
        }
    }
    return true;
}

static bool deductJordanCurveParity() {
    int maxK = rows < cols ? rows : cols;
    static int cutEdges[100];
    for (int k = 1; k <= maxK; k++) {
        // Top-Left
        int count = 0;
        for (int r = 0; r < k; r++) {
            int h = getHEdgeIndex(r, k - 1 - r);
            if (h != -1) cutEdges[count++] = h;
        }
        for (int c = 0; c < k; c++) {
            int v = getVEdgeIndex(k - 1 - c, c);
            if (v != -1) cutEdges[count++] = v;
        }
        if (count > 0) {
            if (!deductCutParity(cutEdges, count)) return false;
        }
        
        // Top-Right
        count = 0;
        for (int r = 0; r < k; r++) {
            int h = getHEdgeIndex(r, cols - k + r);
            if (h != -1) cutEdges[count++] = h;
        }
        for (int c = 0; c < k; c++) {
            int v = getVEdgeIndex(k - 1 - c, cols - c);
            if (v != -1) cutEdges[count++] = v;
        }
        if (count > 0) {
            if (!deductCutParity(cutEdges, count)) return false;
        }
        
        // Bottom-Left
        count = 0;
        for (int c = 0; c < k; c++) {
            int h = getHEdgeIndex(rows - k + 1 + c, c);
            if (h != -1) cutEdges[count++] = h;
        }
        for (int r = 0; r < k; r++) {
            int v = getVEdgeIndex(rows - k + r, r);
            if (v != -1) cutEdges[count++] = v;
        }
        if (count > 0) {
            if (!deductCutParity(cutEdges, count)) return false;
        }
        
        // Bottom-Right
        count = 0;
        for (int i = 0; i < k; i++) {
            int h = getHEdgeIndex(rows - i, cols - k + i);
            if (h != -1) cutEdges[count++] = h;
        }
        for (int i = 0; i < k; i++) {
            int v = getVEdgeIndex(rows - k + i, cols - i);
            if (v != -1) cutEdges[count++] = v;
        }
        if (count > 0) {
            if (!deductCutParity(cutEdges, count)) return false;
        }
    }
    return true;
}

// --- UNIVERSAL PARITY CHECK (TARJAN'S ALGORITHM) ---
static int bridgeTimer = 0;
static int bridgeDisc[MAX_DOTS];
static int bridgeLow[MAX_DOTS];
static bool bridgeVisited[MAX_DOTS];

static inline int min_int(int a, int b) { return a < b ? a : b; }

static bool universalParityDFS(int u, int p, int* out_sum_deg) {
    bridgeVisited[u] = true;
    bridgeTimer++;
    bridgeDisc[u] = bridgeLow[u] = bridgeTimer;

    int edges[4];
    int r = u / (cols + 1);
    int c = u % (cols + 1);
    int count = getDotEdges(r, c, edges);

    int my_sum_deg = 0;

    for (int i = 0; i < count; i++) {
        int e = edges[i];
        
        // Count already drawn lines incident to this dot
        if (edgeStates[e] == 1) {
            my_sum_deg++;
        }
        
        // Only traverse undecided edges to find bridges in the undecided graph
        if (edgeStates[e] != 0) continue; 

        int v;
        if (e < numH) {
            int er = e / cols;
            int ec = e % cols;
            int dotA = er * (cols + 1) + ec;
            v = (dotA == u) ? (dotA + 1) : dotA;
        } else {
            int vIdx = e - numH;
            int er = vIdx / (cols + 1);
            int ec = vIdx % (cols + 1);
            int dotA = er * (cols + 1) + ec;
            v = (dotA == u) ? (dotA + cols + 1) : dotA;
        }

        if (v == p) continue;

        if (bridgeVisited[v]) {
            bridgeLow[u] = min_int(bridgeLow[u], bridgeDisc[v]);
        } else {
            int child_sum_deg = 0;
            if (!universalParityDFS(v, u, &child_sum_deg)) return false;
            if (ac3_progress_flag) return true;
            
            my_sum_deg += child_sum_deg;
            bridgeLow[u] = min_int(bridgeLow[u], bridgeLow[v]);

            if (bridgeLow[v] > bridgeDisc[u]) {
                // 'e' is a bridge in the undecided graph!
                if (child_sum_deg % 2 == 0) {
                    // Even number of lines cross the cut. 'e' must be a cross.
                    if (!setEdgeState(e, -1)) return false;
                } else {
                    // Odd number of lines cross the cut. 'e' must be a line.
                    if (!setEdgeState(e, 1)) return false;
                }
                if (ac3_progress_flag) return true;
            }
        }
    }
    
    *out_sum_deg = my_sum_deg;
    return true;
}

static inline bool runUniversalParityCheck() {
    bridgeTimer = 0;
    memset(bridgeVisited, 0, numDots * sizeof(bool));
    
    for (int i = 0; i < numDots; i++) {
        if (!bridgeVisited[i]) {
            int root_sum_deg = 0;
            if (!universalParityDFS(i, -1, &root_sum_deg)) return false;
            if (ac3_progress_flag) return true;
        }
    }
    return true;
}
// ---------------------------------------------

// Removed old O(V^3) runGF2Solver



static inline bool deductIncremental_internal() {
    ac3_current_rule_id = -1;
    ac3_t_start = emscripten_get_now();
    int loopCount = 0;
    while (true) {
        loopCount++;
        if (loopCount > 10000) {
            printf("[C ERROR] deductIncremental infinite loop detected! stack sizes: cells=%d, dots=%d\n", 
                   cellStackTop, dotStackTop);
            AC3_RETURN_FALSE; // Force stop
        }
        while (cellStackTop > 0 || dotStackTop > 0) {
            if (isDoingLookahead && lookaheadMaxLimit > 0 && lookaheadConfirmedCount >= lookaheadMaxLimit) {
                cellStackTop = 0;
                dotStackTop = 0;
                AC3_RETURN_TRUE;
            }
            // 1. Process cells
            int cellIdx = popCell();
            if (cellIdx != -1) {
                dbgSource = "cell";
                dbgCell = cellIdx;
                dbgDot = -1;
                int r = cellIdx / cols;
                int c = cellIdx % cols;
                int clue = clues[cellIdx];
                if (clue != -1) {
                    int cellEdges[4];
                    getCellEdges(r, c, cellEdges);
                    
                    if (ac3_current_difficulty_limit >= DIFF_BASIC) {
                        RECORD_AC3_TIME(101);
                        int lines = 0;
                        int crosses = 0;
                        int undecided[4];
                        int undecidedCount = 0;
                        
                        for (int j = 0; j < 4; j++) {
                            int idx = cellEdges[j];
                            if (edgeStates[idx] == 1) lines++;
                            else if (edgeStates[idx] == -1) crosses++;
                            else undecided[undecidedCount++] = idx;
                        }
                        
                        if (lines > clue || crosses > (4 - clue)) {
                            AC3_RETURN_FALSE; // Contradiction
                        }
                        
                        if (undecidedCount > 0) {
                            if (lines == clue) {
                                for (int j = 0; j < undecidedCount; j++) {
                                    if (!setEdgeState(undecided[j], -1)) AC3_RETURN_FALSE;
                                }
                            } else if (crosses == (4 - clue)) {
                                for (int j = 0; j < undecidedCount; j++) {
                                    if (!setEdgeState(undecided[j], 1)) AC3_RETURN_FALSE;
                                }
                            }
                        }
                    }

                    if (ac3_current_difficulty_limit >= DIFF_EASY) {
                        int maxHop = (ac3_current_difficulty_limit == DIFF_EASY) ? 2 :
                                     (ac3_current_difficulty_limit == DIFF_MEDIUM ? 4 : 255);
                        if (maxHop > solver_cp_max_hop_cap) maxHop = solver_cp_max_hop_cap;
                        int cpRule = (maxHop == 2) ? 111 : (maxHop == 4 ? 121 : 131);
                        if (IS_RULE_ENABLED(cpRule)) {
                            RECORD_AC3_TIME(cpRule);
                            if (!cpProcessCell(r, c, clue, maxHop, cpRule)) AC3_RETURN_FALSE;
                        }
                    }
                }
            }
            
            // 2. Process dots
            int dotIdx = popDot();
            if (dotIdx != -1) {
                RECORD_AC3_TIME(103);
                dbgSource = "dot";
                dbgDot = dotIdx;
                dbgCell = -1;
                int r = dotIdx / (cols + 1);
                int c = dotIdx % (cols + 1);

                int dotEdges[4];
                int dotEdgesCount = getDotEdges(r, c, dotEdges);
                int lines = 0;
                int crosses = 0;
                int undecided[4];
                int undecidedCount = 0;
                
                for (int i = 0; i < dotEdgesCount; i++) {
                    int edgeIdx = dotEdges[i];
                    if (edgeIdx < 0 || edgeIdx >= numEdges) {
                        crosses++; // Out of bounds is essentially a cross
                        continue;
                    }
                    if (edgeStates[edgeIdx] == 1) lines++;
                    else if (edgeStates[edgeIdx] == -1) crosses++;
                    else {
                        // --- PREMATURE LOOP PREVENTION (OPTIMIZED CORRIDOR METHOD) ---
                        if (!restrictLogicToLocal && ac3_current_difficulty_limit >= DIFF_GLOBAL_2) {
                            int dotA, dotB;
                            int rA, cA, rB, cB;
                            if (edgeIdx < numH) {
                                rA = edgeIdx / cols;
                                cA = edgeIdx % cols;
                                dotA = rA * (cols + 1) + cA;
                                dotB = dotA + 1;
                                rB = rA;
                                cB = cA + 1;
                            } else {
                                int vIdx = edgeIdx - numH;
                                rA = vIdx / (cols + 1);
                                cA = vIdx % (cols + 1);
                                dotA = rA * (cols + 1) + cA;
                                dotB = dotA + (cols + 1);
                                rB = rA + 1;
                                cB = cA;
                            }
                            int startDsu = dsuFind(dotA);
                            if (startDsu != dsuFind(dotB)) {
                                int corridor_prev_rule_id = ac3_current_rule_id;
                                RECORD_AC3_TIME(145);
                                
                                int traceEdges[16]; 
                                int traceCount = 0;
                                
                                int currDot = (dsuFind(dotA) == startDsu) ? dotB : dotA;
                                int curr_r = (dsuFind(dotA) == startDsu) ? rB : rA;
                                int curr_c = (dsuFind(dotA) == startDsu) ? cB : cA;
                                int currEdge = edgeIdx;
                                bool formsLoop = false;
                                
                                while (traceCount < 15) {
                                    if (dsuFind(currDot) == startDsu) {
                                        formsLoop = true;
                                        break;
                                    }
                                    
                                    int nextEdges[4];
                                    nextEdges[0] = (curr_r > 0) ? (numH + (curr_r - 1) * (cols + 1) + curr_c) : numEdges; // Up
                                    nextEdges[1] = (curr_r < rows) ? (numH + curr_r * (cols + 1) + curr_c) : numEdges;   // Down
                                    nextEdges[2] = (curr_c > 0) ? (curr_r * cols + curr_c - 1) : numEdges;               // Left
                                    nextEdges[3] = (curr_c < cols) ? (curr_r * cols + curr_c) : numEdges;                // Right
                                    
                                    int nLines = 0;
                                    int nUndecided[4];
                                    int nUndecidedCount = 0;
                                    
                                    for (int k = 0; k < 4; k++) {
                                        int nEdge = nextEdges[k];
                                        if (nEdge == numEdges) continue;
                                        if (edgeStates[nEdge] == 1) nLines++;
                                        else if (edgeStates[nEdge] == 0) nUndecided[nUndecidedCount++] = nEdge;
                                    }
                                    
                                    if (nLines > 0) break; 
                                    if (nUndecidedCount != 2) break; 
                                    
                                    currEdge = (nUndecided[0] == currEdge) ? nUndecided[1] : nUndecided[0];
                                    traceEdges[traceCount++] = currEdge;
                                    
                                    int nDotA, nDotB;
                                    int nrA, ncA, nrB, ncB;
                                    if (currEdge < numH) {
                                        nrA = currEdge / cols;
                                        ncA = currEdge % cols;
                                        nDotA = nrA * (cols + 1) + ncA;
                                        nDotB = nDotA + 1;
                                        nrB = nrA;
                                        ncB = ncA + 1;
                                    } else {
                                        int vIdx = currEdge - numH;
                                        nrA = vIdx / (cols + 1);
                                        ncA = vIdx % (cols + 1);
                                        nDotA = nrA * (cols + 1) + ncA;
                                        nDotB = nDotA + (cols + 1);
                                        nrB = nrA + 1;
                                        ncB = ncA;
                                    }
                                    if (nDotA == currDot) {
                                        currDot = nDotB;
                                        curr_r = nrB;
                                        curr_c = ncB;
                                    } else {
                                        currDot = nDotA;
                                        curr_r = nrA;
                                        curr_c = ncA;
                                    }
                                } 
                                
                                if (formsLoop) {
                                    for (int k = 0; k < traceCount; k++) edgeStates[traceEdges[k]] = 1;
                                    edgeStates[edgeIdx] = 1;
                                    bool solved = isSolved();
                                    edgeStates[edgeIdx] = 0;
                                    for (int k = 0; k < traceCount; k++) edgeStates[traceEdges[k]] = 0;
                                    
                                    if (!solved) {
                                        bool res = setEdgeState(edgeIdx, -1);
                                        if (!res) {
                                            RECORD_AC3_TIME(corridor_prev_rule_id);
                                            AC3_RETURN_FALSE;
                                        }
                                        crosses++;
                                        RECORD_AC3_TIME(corridor_prev_rule_id);
                                        continue;
                                    }
                                }
                                RECORD_AC3_TIME(corridor_prev_rule_id);
                            }
                        }
                        
                        undecided[undecidedCount++] = edgeIdx;
                    }
                }
                
                if (lines > 2) {
                    AC3_RETURN_FALSE; // Contradiction: degree limit exceeded
                }
                
                if (undecidedCount > 0) {
                    if (lines == 2) {
                        for (int j = 0; j < undecidedCount; j++) {
                            if (!setEdgeState(undecided[j], -1)) {
                                AC3_RETURN_FALSE;
                            }
                        }
                    } else if (lines == 1 && undecidedCount == 1) {
                        if (!setEdgeState(undecided[0], 1)) {
                            AC3_RETURN_FALSE;
                        }
                    } else if (lines == 0 && undecidedCount == 1) {
                        if (!setEdgeState(undecided[0], -1)) {
                            AC3_RETURN_FALSE;
                        }
                    }
                } else {
                    if (lines != 0 && lines != 2) {
                        AC3_RETURN_FALSE; // Contradiction: degree must be 0 or 2
                    }
                }

                if (ac3_current_difficulty_limit >= DIFF_EASY) {
                    int maxHop = (ac3_current_difficulty_limit == DIFF_EASY) ? 2 :
                                 (ac3_current_difficulty_limit == DIFF_MEDIUM ? 4 : 255);
                    if (maxHop > solver_cp_max_hop_cap) maxHop = solver_cp_max_hop_cap;
                    int cpRule = (maxHop == 2) ? 111 : (maxHop == 4 ? 121 : 131);
                    if (IS_RULE_ENABLED(cpRule)) {
                        RECORD_AC3_TIME(cpRule);
                        if (!cpProcessDot(r, c, maxHop, cpRule)) AC3_RETURN_FALSE;
                    }
                }
            }
            
            // 3. Process GF(2) (Flush if disabled)
            if (!enableGF2) {
                gf2_queue_head = gf2_queue_tail; // Flush
            }
        }
        
        if (restrictLogicToLocal) {
            gf2_queue_head = gf2_queue_tail; // Flush the GF2 queue
            if (cellStackTop == 0 && dotStackTop == 0) {
                break;
            }
            continue;
        }
            
        // Check Jordan Curve Parity (142) and Inside/Outside Coloring (144)
        if (ac3_current_difficulty_limit == DIFF_GLOBAL_1 || (ac3_current_difficulty_limit > DIFF_GLOBAL_1 && (isDoingLookahead || ac3_progress_flag))) {
            if (IS_RULE_ENABLED(142)) {
                RECORD_AC3_TIME(142);
                if (!deductJordanCurveParity()) AC3_RETURN_FALSE;
            }
            
            if (IS_RULE_ENABLED(144)) {
                RECORD_AC3_TIME(144);
                if (!applyInsideOutsideColoring()) AC3_RETURN_FALSE;
            }
        }
        
        if (ac3_current_difficulty_limit == DIFF_GLOBAL_2 || (ac3_current_difficulty_limit > DIFF_GLOBAL_2 && (isDoingLookahead || ac3_progress_flag))) {
            if (IS_RULE_ENABLED(143)) {
                RECORD_AC3_TIME(143);
                if (!applyVirtualPathLogic()) AC3_RETURN_FALSE;
            }
        }
        
        bool cycleChanged = false;
        if (ac3_current_difficulty_limit == DIFF_GLOBAL_2 || (ac3_current_difficulty_limit > DIFF_GLOBAL_2 && (isDoingLookahead || ac3_progress_flag))) {
            if (IS_RULE_ENABLED(141)) {
                RECORD_AC3_TIME(141);
                for (int i = 0; i < numEdges; i++) {
                if (edgeStates[i] == 0) {
                int dotA, dotB;
                if (i < numH) {
                    int rr = i / cols;
                    int cc = i % cols;
                    dotA = rr * (cols + 1) + cc;
                    dotB = dotA + 1;
                } else {
                    int vIdx = i - numH;
                    int rr = vIdx / (cols + 1);
                    int cc = vIdx % (cols + 1);
                    dotA = rr * (cols + 1) + cc;
                    dotB = dotA + (cols + 1);
                }
                if (dsuFind(dotA) == dsuFind(dotB)) {
                    edgeStates[i] = 1;
                    bool solved = isSolved();
                    edgeStates[i] = 0;
                    if (!solved) {
                        if (!setEdgeState(i, -1)) AC3_RETURN_FALSE;
                        if (edgeStates[i] == -1) cycleChanged = true;
                    }
                }
                }
                }
            }
        }
        
        if (cellStackTop == 0 && dotStackTop == 0 && !cycleChanged) {
            // Only when absolutely everything is exhausted, run the O(V+E) Bridge Detection
            if (ac3_current_difficulty_limit == DIFF_GLOBAL_3 || (ac3_current_difficulty_limit > DIFF_GLOBAL_3 && (isDoingLookahead || ac3_progress_flag))) { 
                if (IS_RULE_ENABLED(152)) {
                    RECORD_AC3_TIME(152); 
                    if (!runUniversalParityCheck()) AC3_RETURN_FALSE; 
                    if (ac3_progress_flag) AC3_RETURN_TRUE;
                }
            }
            
            if ((ac3_current_difficulty_limit == DIFF_EXTREME || (ac3_current_difficulty_limit > DIFF_EXTREME && ac3_progress_flag)) && !isDoingLookahead && !restrictLogicToLocal) {
                if (IS_RULE_ENABLED(161)) {
                    RECORD_AC3_TIME(161);
                    if (!applyLUT()) AC3_RETURN_FALSE;
                    if (ac3_progress_flag) AC3_RETURN_TRUE;
                    RECORD_AC3_TIME(161);
                    if (!applyBoundaryLUTs()) AC3_RETURN_FALSE;
                    if (ac3_progress_flag) AC3_RETURN_TRUE;
                }
            }
            
            if (cellStackTop == 0 && dotStackTop == 0) {
                break;
            }
        }
    }
    AC3_RETURN_TRUE;
}

static inline bool deductIncremental() {
    double t0 = emscripten_get_now();
    while (true) {
        if (!deductIncremental_internal()) {
            perf_ac3 += emscripten_get_now() - t0;
            return false;
        }
        
        // Lightweight simulative Look-ahead (3-tier)
        if (!isDoingLookahead && !ac3_progress_flag) {
            if (enableSimLookahead) {
                int ret = 0;
                if (ac3_current_difficulty_limit == DIFF_GLOBAL_4) {
                    // Tier 3: Full sim-lookahead on all edges (difficulty 9)
                    ret = applyLightweightLookahead_Full();
                } else if (ac3_current_difficulty_limit == DIFF_EXTREME) {
                    // Tier 2: Contradiction detection from endpoints (difficulty 8)
                    ret = applyLightweightLookahead_Endpoint();
                } else if (ac3_current_difficulty_limit == DIFF_GLOBAL_3) {
                    // Tier 1: Loop detection only from endpoints (difficulty 7)
                    ret = applyLightweightLookahead_LoopOnly();
                }
                if (ret == -1) {
                    perf_ac3 += emscripten_get_now() - t0;
                    return false; // Contradiction
                }
                if (ret == 1) {
                    // Progress made! Break out to return control to difficulty escalation (level 1)
                    break;
                }
            }
            
            // GF2 Parity Check as last resort (Difficulty 9)
            if (enableGF2 && (!gf2_initialized || gf2_queue_head < gf2_queue_tail) && ac3_current_difficulty_limit == DIFF_GLOBAL_4) {
                RECORD_AC3_TIME(151);
                if (!batchUpdateGlobalGF2()) {
                    perf_ac3 += emscripten_get_now() - t0;
                    return false;
                }
                RECORD_AC3_TIME(-1);
                if (ac3_progress_flag) {
                    break;
                }
            }
        }
        break;
    }
    perf_ac3 += emscripten_get_now() - t0;
    return true;
}

EMSCRIPTEN_KEEPALIVE
bool deduct() {
    deduction_history_count = 0;
    dsuInitFromCurrent();
    clearStacks();
    
    if (!applyStaticRules()) {
        return false;
    }
    
    // Push all cells and dots to stacks so that deductIncremental evaluates the entire board.
    // This is necessary because JS writes directly to edgeStates without calling setEdgeState,
    // and applyStaticRules() clears the stacks.
    for (int r = 0; r <= rows; r++) {
        for (int c = 0; c <= cols; c++) {
            pushDot(r, c);
        }
    }
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            pushCell(r, c);
        }
    }
    
    ac3_current_difficulty_limit = 1;
    while (ac3_current_difficulty_limit <= solver_max_difficulty) {
        ac3_progress_flag = false;
        if (!deductIncremental()) return false;
        if (ac3_progress_flag) {
            ac3_current_difficulty_limit = 1;
        } else {
            ac3_current_difficulty_limit++;
            if (ac3_current_difficulty_limit == DIFF_GLOBAL_1 && !IS_RULE_ENABLED(142) && !IS_RULE_ENABLED(144)) {
                ac3_current_difficulty_limit++;
            }
            if (ac3_current_difficulty_limit <= DIFF_HARD) {
                for (int r = 0; r <= rows; r++) { for (int c = 0; c <= cols; c++) pushDot(r, c); }
                for (int r = 0; r < rows; r++) { for (int c = 0; c < cols; c++) pushCell(r, c); }
            }
        }
    }
    return true;
}

// SOLVED STATE VERIFICATION
EMSCRIPTEN_KEEPALIVE
bool isSolved() {
    // Undecided edges check removed to allow leaf pruning. Complete checks are handled during backtracking leaves.

    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            int clue = clues[r * cols + c];
            if (clue == -1) continue;

            int cellEdges[4];
            getCellEdges(r, c, cellEdges);
            int lines = 0;
            for (int j = 0; j < 4; j++) {
                if (edgeStates[cellEdges[j]] == 1) lines++;
            }
            if (lines != clue) return false;
        }
    }

    memset(adjCount, 0, sizeof(adjCount));
    int edgeCount = 0;

    for (int r = 0; r <= rows; r++) {
        for (int c = 0; c <= cols; c++) {
            int dotId = r * (cols + 1) + c;
            if (c < cols) {
                int hIdx = r * cols + c;
                if (edgeStates[hIdx] == 1) {
                    int neighbor = dotId + 1;
                    adj[dotId][adjCount[dotId]++] = neighbor;
                    adj[neighbor][adjCount[neighbor]++] = dotId;
                    edgeCount++;
                }
            }
            if (r < rows) {
                int vIdx = numH + r * (cols + 1) + c;
                if (edgeStates[vIdx] == 1) {
                    int neighbor = dotId + (cols + 1);
                    adj[dotId][adjCount[dotId]++] = neighbor;
                    adj[neighbor][adjCount[neighbor]++] = dotId;
                    edgeCount++;
                }
            }
        }
    }

    if (edgeCount == 0) return false;

    int startDot = -1;
    for (int i = 0; i < numDots; i++) {
        int deg = adjCount[i];
        if (deg != 0 && deg != 2) return false;
        if (deg == 2 && startDot == -1) {
            startDot = i;
        }
    }

    if (startDot == -1) return false;

    memset(visitedDots, 0, sizeof(visitedDots));
    int curr = startDot;
    int prev = -1;
    int visitedCount = 0;

    while (true) {
        visitedDots[curr] = true;
        visitedCount++;

        int next = -1;
        for (int j = 0; j < adjCount[curr]; j++) {
            int n = adj[curr][j];
            if (n != prev) {
                next = n;
                break;
            }
        }

        if (next == -1) return false;

        if (visitedDots[next]) {
            if (next == startDot) break;
            return false; // Intersects itself
        }

        prev = curr;
        curr = next;
    }

    int activeDots = 0;
    for (int i = 0; i < numDots; i++) {
        if (adjCount[i] == 2) activeDots++;
    }

    return visitedCount == activeDots;
}


// BACKTRACK ENGINE
#define MAX_SOLUTIONS 2
static int8_t foundSolutions[MAX_SOLUTIONS][MAX_EDGES];
static int foundSolutionsCount = 0;
static int explorationSteps = 0;
static bool isTimeout = false;



double calculateConsecutive3Penalty() {
    double totalPenalty = 0.0;
    static bool visitedH[MAX_ROWS][MAX_COLS];
    static bool visitedV[MAX_ROWS][MAX_COLS];
    static bool visitedDR[MAX_ROWS][MAX_COLS]; // Down-Right
    static bool visitedDL[MAX_ROWS][MAX_COLS]; // Down-Left
    
    memset(visitedH, 0, sizeof(visitedH));
    memset(visitedV, 0, sizeof(visitedV));
    memset(visitedDR, 0, sizeof(visitedDR));
    memset(visitedDL, 0, sizeof(visitedDL));
    
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            if (clues[r * cols + c] == 3) {
                // 1. Horizontal Chain
                if (!visitedH[r][c]) {
                    int L = 0;
                    while (c + L < cols && clues[r * cols + (c + L)] == 3) {
                        visitedH[r][c + L] = true;
                        L++;
                    }
                    if (L >= 4) totalPenalty += 100.0 * pow(3.0, L - 3);
                }
                
                // 2. Vertical Chain
                if (!visitedV[r][c]) {
                    int L = 0;
                    while (r + L < rows && clues[(r + L) * cols + c] == 3) {
                        visitedV[r + L][c] = true;
                        L++;
                    }
                    if (L >= 4) totalPenalty += 100.0 * pow(3.0, L - 3);
                }
                
                // 3. Diagonal Down-Right
                if (!visitedDR[r][c]) {
                    int L = 0;
                    while (r + L < rows && c + L < cols && clues[(r + L) * cols + (c + L)] == 3) {
                        visitedDR[r + L][c + L] = true;
                        L++;
                    }
                    if (L >= 4) totalPenalty += 100.0 * pow(3.0, L - 3);
                }
                
                // 4. Diagonal Down-Left
                if (!visitedDL[r][c]) {
                    int L = 0;
                    while (r + L < rows && c - L >= 0 && clues[(r + L) * cols + (c - L)] == 3) {
                        visitedDL[r + L][c - L] = true;
                        L++;
                    }
                    if (L >= 4) totalPenalty += 100.0 * pow(3.0, L - 3);
                }
            }
        }
    }
    return totalPenalty;
}

double calculateZigzagBendPenalty() {
    // Populate adj and adjCount from current edgeStates
    memset(adjCount, 0, sizeof(adjCount));
    for (int r = 0; r <= rows; r++) {
        for (int c = 0; c <= cols; c++) {
            int dotId = r * (cols + 1) + c;
            if (c < cols) {
                int hIdx = r * cols + c;
                if (edgeStates[hIdx] == 1) {
                    int neighborId = dotId + 1;
                    adj[dotId][adjCount[dotId]++] = neighborId;
                    adj[neighborId][adjCount[neighborId]++] = dotId;
                }
            }
            if (r < rows) {
                int vIdx = numH + r * (cols + 1) + c;
                if (edgeStates[vIdx] == 1) {
                    int neighborId = dotId + (cols + 1);
                    adj[dotId][adjCount[dotId]++] = neighborId;
                    adj[neighborId][adjCount[neighborId]++] = dotId;
                }
            }
        }
    }

    // 1. Find start vertex of the loop
    int startDot = -1;
    for (int i = 0; i < numDots; i++) {
        if (adjCount[i] == 2) { startDot = i; break; }
    }
    if (startDot == -1) return 0.0;

    // 2. Trace path vertices
    static int path[MAX_DOTS];
    int pathCount = 0;
    static bool visited[MAX_DOTS];
    memset(visited, 0, sizeof(visited));
    
    int curr = startDot, prev = -1;
    while (true) {
        path[pathCount++] = curr;
        visited[curr] = true;
        int next = -1;
        for (int j = 0; j < adjCount[curr]; j++) {
            if (adj[curr][j] != prev) { next = adj[curr][j]; break; }
        }
        if (next == -1 || next == startDot || visited[next]) break;
        prev = curr;
        curr = next;
    }
    if (pathCount < 4) return 0.0;

    // 3. Extract directions
    static int dirs[MAX_DOTS];
    int dirCount = 0;
    for (int i = 0; i < pathCount; i++) {
        int d1 = path[i], d2 = path[(i + 1) % pathCount];
        int r1 = d1 / (cols + 1), c1 = d1 % (cols + 1);
        int r2 = d2 / (cols + 1), c2 = d2 % (cols + 1);
        int dir = (r2 == r1-1) ? 0 : (r2 == r1+1) ? 1 : (c2 == c1-1) ? 2 : (c2 == c1+1) ? 3 : -1;
        if (dir != -1) dirs[dirCount++] = dir;
    }

    // 4. Compress collinear segments
    static int compDirs[MAX_DOTS];
    int compCount = 0;
    if (dirCount > 0) {
        compDirs[compCount++] = dirs[0];
        for (int i = 1; i < dirCount; i++) {
            if (dirs[i] != compDirs[compCount - 1]) compDirs[compCount++] = dirs[i];
        }
        if (compCount > 1 && compDirs[0] == compDirs[compCount - 1]) compCount--;
    }
    if (compCount < 4) return 0.0;

    // 5. Evaluate alternating bend chains
    double totalPenalty = 0.0;
    for (int i = 0; i < compCount; i++) {
        int L = 2;
        while (L < compCount && compDirs[(i + L) % compCount] == compDirs[(i + L - 2) % compCount]) {
            L++;
        }
        if (L >= 5) {
            // Guarantee maximality: ensure previous element did not alternate
            int prevIdx = (i - 1 + compCount) % compCount;
            if (compDirs[prevIdx] != compDirs[(i + 1) % compCount]) {
                double effectiveL = (L > 8) ? 8.0 : (double)L;
                totalPenalty += 150.0 * pow(2.5, effectiveL - 4.0);
            }
        }
    }
    return totalPenalty;
}

static inline bool isEdgeConstrained(int e) {
    return true;
}

int lookaheadEdgeTests = 0;
int staticRuleEdgesTotal = 0;
int lutEdgesTotal = 0;
int lookaheadForcedEdgesTotal = 0;

int check_human_solvability() {
    last_solved_max_difficulty = 1;
    deduction_history_count = 0;
    dsuInitFromCurrent();
    clearStacks();
    
    lookaheadConfirmedCount = 0;
    
    // 1. Seed AC-3 queue is removed. applyStaticRules handles pushing changed elements automatically.
    
    if (!applyStaticRules()) {
        return -10; // Contradiction
    }
    
    while (true) {
        bool progressInPhase = false;
        
        if (enable_deduction_logging) {
            ac3_current_difficulty_limit = 1;
            while (ac3_current_difficulty_limit <= DIFF_LOOKAHEAD) {
                int edges_before = 0;
                for(int i=0; i<numEdges; i++) if (edgeStates[i] != 0) edges_before++;
                
                ac3_progress_flag = false;
                if (!deductIncremental()) {
                    return -11;
                }
                if (ac3_breakpoint_triggered) {
                    return 0; // Immediate breakpoint stop
                }
                
                int edges_after = 0;
                for(int i=0; i<numEdges; i++) if (edgeStates[i] != 0) edges_after++;
                
                if (edges_after > edges_before) {
                    ac3_current_difficulty_limit = 1;
                    progressInPhase = true;
                } else {
                    ac3_current_difficulty_limit++;
                    if (ac3_current_difficulty_limit == DIFF_GLOBAL_1 && !IS_RULE_ENABLED(142) && !IS_RULE_ENABLED(144)) {
                        ac3_current_difficulty_limit++;
                    }
                    if (ac3_current_difficulty_limit <= DIFF_HARD) {
                        for (int r = 0; r <= rows; r++) { for (int c = 0; c <= cols; c++) pushDot(r, c); }
                        for (int r = 0; r < rows; r++) { for (int c = 0; c < cols; c++) pushCell(r, c); }
                    }
                }
                
                bool allDecided = true;
                for (int i = 0; i < numEdges; i++) {
                    if (edgeStates[i] == 0) { allDecided = false; break; }
                }
                if (allDecided) return isSolved() ? 1 : 0;
            }
        } else {
            // Lightweight difficulty escalation: try easy rules first, escalate only when stuck
            // Enforce "tokiaji": after a hard breakthrough (diff >= threshold), at least MIN_EASY_CASCADE easy steps are required
            int hard_technique_threshold = DIFF_GLOBAL_3; // All Lookaheads (Diff 7+) and GF2 (Diff 9) are considered hard techniques
            #define MIN_EASY_CASCADE 5                      // Minimum easy steps required after a hard breakthrough
            int hard_breakthrough_count = 0;
            int easy_cascade_count = 0;
            
            ac3_current_difficulty_limit = 1;
            while (ac3_current_difficulty_limit <= solver_max_difficulty) {
                ac3_progress_flag = false;
                int hist_before = deduction_history_count;
                if (!deductIncremental()) return 0;
                int edges_deduced = deduction_history_count - hist_before;
                
                if (ac3_progress_flag) {
                    if (ac3_current_difficulty_limit > last_solved_max_difficulty) {
                        last_solved_max_difficulty = ac3_current_difficulty_limit;
                    }
                    if (ac3_current_difficulty_limit >= hard_technique_threshold) {
                        // Hard technique was needed for this breakthrough
                        if (enforceTokiaji && solver_max_difficulty < DIFF_EXTREME && hard_breakthrough_count > 0 && easy_cascade_count > 0 && easy_cascade_count < MIN_EASY_CASCADE) {
                            return -3; // Solvable but poor tokiaji: insufficient easy cascade after hard step
                        }
                        if (hard_breakthrough_count == 0 || easy_cascade_count > 0) {
                            hard_breakthrough_count++;
                        }
                        easy_cascade_count = 0;
                    } else {
                        // Easy/medium technique made progress - accumulate actual deduced edge count
                        easy_cascade_count += (edges_deduced > 0) ? edges_deduced : 1;
                    }
                    ac3_current_difficulty_limit = 1; // Progress! Reset to easy rules
                    progressInPhase = true;
                } else {
                    ac3_current_difficulty_limit++; // No progress, escalate
                    if (ac3_current_difficulty_limit == DIFF_GLOBAL_1 && !IS_RULE_ENABLED(142) && !IS_RULE_ENABLED(144)) {
                        ac3_current_difficulty_limit++;
                    }
                    if (ac3_current_difficulty_limit <= DIFF_HARD) {
                        for (int r = 0; r <= rows; r++) { for (int c = 0; c <= cols; c++) pushDot(r, c); }
                        for (int r = 0; r < rows; r++) { for (int c = 0; c < cols; c++) pushCell(r, c); }
                    }
                }
                
                bool allDecided = true;
                for (int i = 0; i < numEdges; i++) {
                    if (edgeStates[i] == 0) { allDecided = false; break; }
                }
                if (allDecided) return isSolved() ? 1 : 0;
            }
        }
        
        // In deduction logging mode, run 1-step lookahead as Level 10 logic.
        bool lookaheadFound = false;
        double t_lookahead_start = emscripten_get_now();
        
        if (lookaheadMaxLimit > 0 && IS_RULE_ENABLED(200)) {        
            static CpEqBackup backupCpEq;
            for (int i = 0; i < numEdges; i++) {
            if (edgeStates[i] == 0) {
                if (!isEdgeConstrained(i)) continue; // Prune unconstrained edges
                
                // Scenario A: Assume Line (1)
                int checkpoint = dsuHistoryCount;
                int8_t backupEdges[MAX_EDGES];
                memcpy(backupEdges, edgeStates, numEdges);
                cpSaveState(&backupCpEq);
                
                lookaheadConfirmedCount = 0;
                isDoingLookahead = true;
                lookaheadEdgeTests++;
                
                int oldLimit = lookaheadMaxLimit;
                lookaheadMaxLimit = 0; 
                bool lineSuccess = setEdgeState(i, 1) && deductIncremental();
                int8_t lineEdges[MAX_EDGES];
                if (lineSuccess) {
                    memcpy(lineEdges, edgeStates, numEdges);
                }
                lookaheadMaxLimit = oldLimit;
                isDoingLookahead = false;
                
                dsuRollback(checkpoint);
                memcpy(edgeStates, backupEdges, numEdges);
                cpRestoreState(&backupCpEq);
                gf2_initialized = false;
                gf2_queue_head = 0; gf2_queue_tail = 0;
                clearStacks();
                
                if (!lineSuccess) {
                    extern int lookaheadForcedEdgesTotal;
                    lookaheadForcedEdgesTotal++;
                    
                    RECORD_AC3_TIME(200);
                    if (!setEdgeState(i, -1)) return 0;
                    
                    lookaheadFound = true;
                    for(int r=0; r<rows; r++) for(int c=0; c<cols; c++) cellStack[cellStackTop++] = r*cols+c;
                    for(int r=0; r<=rows; r++) for(int c=0; c<=cols; c++) dotStack[dotStackTop++] = r*(cols+1)+c;
                    break;
                }
                
                // Scenario B: Assume Cross (-1)
                checkpoint = dsuHistoryCount;
                memcpy(backupEdges, edgeStates, numEdges);
                cpSaveState(&backupCpEq);
                
                lookaheadConfirmedCount = 0;
                isDoingLookahead = true;
                lookaheadEdgeTests++;
                
                oldLimit = lookaheadMaxLimit;
                lookaheadMaxLimit = 0;
                bool crossSuccess = setEdgeState(i, -1) && deductIncremental();
                
                bool forcedFound = false;
                int forcedEdges[MAX_EDGES];
                int8_t forcedStates[MAX_EDGES];
                int forcedCount = 0;
                
                if (crossSuccess) {
                    for (int j = 0; j < numEdges; j++) {
                        if (backupEdges[j] == 0 && lineEdges[j] != 0 && lineEdges[j] == edgeStates[j]) {
                            forcedEdges[forcedCount] = j;
                            forcedStates[forcedCount] = lineEdges[j];
                            forcedCount++;
                        }
                    }
                }
                
                lookaheadMaxLimit = oldLimit;
                isDoingLookahead = false;
                
                dsuRollback(checkpoint);
                memcpy(edgeStates, backupEdges, numEdges);
                cpRestoreState(&backupCpEq);
                gf2_initialized = false;
                gf2_queue_head = 0; gf2_queue_tail = 0;
                clearStacks();
                
                if (!crossSuccess) {
                    extern int lookaheadForcedEdgesTotal;
                    lookaheadForcedEdgesTotal++;
                    
                    RECORD_AC3_TIME(200);
                    if (!setEdgeState(i, 1)) return 0;
                    
                    lookaheadFound = true;
                    for(int r=0; r<rows; r++) for(int c=0; c<cols; c++) cellStack[cellStackTop++] = r*cols+c;
                    for(int r=0; r<=rows; r++) for(int c=0; c<=cols; c++) dotStack[dotStackTop++] = r*(cols+1)+c;
                    break;
                } else if (forcedCount > 0) {
                    extern int lookaheadForcedEdgesTotal;
                    lookaheadForcedEdgesTotal += forcedCount;
                    
                    RECORD_AC3_TIME(201);
                    for (int k = 0; k < forcedCount; k++) {
                        if (!setEdgeState(forcedEdges[k], forcedStates[k])) return 0;
                    }
                    lookaheadFound = true;
                    for(int r=0; r<rows; r++) for(int c=0; c<cols; c++) cellStack[cellStackTop++] = r*cols+c;
                    for(int r=0; r<=rows; r++) for(int c=0; c<=cols; c++) dotStack[dotStackTop++] = r*(cols+1)+c;
                    break;
                }
            }
        }
        }
        perf_lookahead += emscripten_get_now() - t_lookahead_start;
        
        bool allDecided = true;
        for (int i = 0; i < numEdges; i++) {
            if (edgeStates[i] == 0) { allDecided = false; break; }
        }
        if (allDecided) return isSolved() ? 1 : 0;
        
        if (!lookaheadFound) {
            return -2; // Stalled: even Lookahead could not find anything
        }
    }
}

EMSCRIPTEN_KEEPALIVE
int apply_lookahead_once() {
    // 1. Run full deduct() to populate DSU, stacks, and propagate current edgeStates.
    if (!deduct()) return -1;

    int found = 0;
    int constrained_count = 0;
    static CpEqBackup backupCpEq;
    for (int i = 0; i < numEdges; i++) {
        if (edgeStates[i] == 0) {
            if (!isEdgeConstrained(i)) continue;
            constrained_count++;
            
            // Assume Line (1)
            int checkpoint = dsuHistoryCount;
            int8_t backupEdges[MAX_EDGES];
            memcpy(backupEdges, edgeStates, numEdges);
            cpSaveState(&backupCpEq);
            
            isDoingLookahead = true;
            int oldLimit = lookaheadMaxLimit;
            lookaheadMaxLimit = 0;
            bool lineSuccess = setEdgeState(i, 1) && deductIncremental();
            lookaheadMaxLimit = oldLimit;
            isDoingLookahead = false;
            
            dsuRollback(checkpoint);
            memcpy(edgeStates, backupEdges, numEdges);
            cpRestoreState(&backupCpEq);
            gf2_initialized = false;
            gf2_queue_head = 0; gf2_queue_tail = 0;
            clearStacks();
            
            if (!lineSuccess) {
                deduction_history_count = 0;
                RECORD_AC3_TIME(200); // Lookahead (Contradiction on Line)
                if (!setEdgeState(i, -1)) return -1;
                if (!deductIncremental()) return -1;
                found++;
                continue; // Move to next edge
            }
            
            // Assume Cross (-1)
            checkpoint = dsuHistoryCount;
            memcpy(backupEdges, edgeStates, numEdges);
            cpSaveState(&backupCpEq);
            
            isDoingLookahead = true;
            oldLimit = lookaheadMaxLimit;
            lookaheadMaxLimit = 0;
            bool crossSuccess = setEdgeState(i, -1) && deductIncremental();
            lookaheadMaxLimit = oldLimit;
            isDoingLookahead = false;
            
            dsuRollback(checkpoint);
            memcpy(edgeStates, backupEdges, numEdges);
            cpRestoreState(&backupCpEq);
            gf2_initialized = false;
            gf2_queue_head = 0; gf2_queue_tail = 0;
            clearStacks();
            
            if (!crossSuccess) {
                deduction_history_count = 0;
                RECORD_AC3_TIME(200); // Lookahead (Contradiction on Cross)
                if (!setEdgeState(i, 1)) return -1;
                if (!deductIncremental()) return -1;
                found++;
            }
        }
    }
    
    printf("[WASM Lookahead] Checked %d constrained edges. Found %d forced edges.\n", constrained_count, found);
    return found;
}

EMSCRIPTEN_KEEPALIVE
int solve_puzzle_wasm(bool findSingle, int maxSteps) {
    foundSolutionsCount = 0;
    memset(foundSolutions, 0, sizeof(foundSolutions));

    // Enable full heuristics (Lookahead, GF2, etc.) equivalent to analyze_puzzle
    restrictLogicToLocal = false;
    enableGF2 = true;
    enableSimLookahead = true;
    enforceTokiaji = false;
    solver_cp_max_hop_cap = 255;
    solver_eq_adjacent_only = false;
    lookaheadMaxLimit = 100;
    simLookaheadMaxLimit = 0; // Unlimited for puzzle loading / verification
    solver_max_difficulty = DIFF_LOOKAHEAD;

    dsuInitFromCurrent();
    clearStacks();

    int result = check_human_solvability();

    if (result == 1) {
        memcpy(foundSolutions[0], edgeStates, numEdges);
        foundSolutionsCount = 1;
    }

    return foundSolutionsCount;
}

EMSCRIPTEN_KEEPALIVE
int8_t* get_solution_ptr(int idx) {
    if (idx < 0 || idx >= MAX_SOLUTIONS) return NULL;
    return foundSolutions[idx];
}

// -------------------------------------------------------------
// PUZZLE GENERATOR ENGINE IN C
// -------------------------------------------------------------

static inline int getCell(int r, int c, int8_t cells[MAX_ROWS][MAX_COLS]) {
    if (r < 0 || r >= rows || c < 0 || c >= cols) return 0;
    return cells[r][c];
}

// Inside 3x3 Outside Block check
static int count3x3OutsideBlocks(int8_t cells[MAX_ROWS][MAX_COLS]) {
    int count = 0;
    for (int r = 0; r < rows - 2; r++) {
        for (int c = 0; c < cols - 2; c++) {
            bool isAllOutside = true;
            for (int i = 0; i < 3; i++) {
                for (int j = 0; j < 3; j++) {
                    if (cells[r + i][c + j] != 0) {
                        isAllOutside = false;
                        break;
                    }
                }
                if (!isAllOutside) break;
            }
            if (isAllOutside) count++;
        }
    }
    return count;
}

// Check sector coverage
static bool checkSectorCoverage(int8_t cells[MAX_ROWS][MAX_COLS], int numSectorsX, int numSectorsY) {
    bool sectors[4][4];
    memset(sectors, 0, sizeof(sectors));

    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            if (cells[r][c] == 1) {
                int sy = (r * numSectorsY) / rows;
                int sx = (c * numSectorsX) / cols;
                if (sy >= 0 && sy < numSectorsY && sx >= 0 && sx < numSectorsX) {
                    sectors[sy][sx] = true;
                }
            }
        }
    }

    for (int sy = 0; sy < numSectorsY; sy++) {
        for (int sx = 0; sx < numSectorsX; sx++) {
            if (!sectors[sy][sx]) return false;
        }
    }
    return true;
}

// BFS check outside connectivity
static bool checkOutsideConnectivity(int8_t cells[MAX_ROWS][MAX_COLS]) {
    memset(visitedCells, 0, sizeof(visitedCells));
    int outsideCount = 0;
    int qHead = 0;
    int qTail = 0;

    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            if (cells[r][c] == 0) {
                outsideCount++;
                bool isBorder = (r == 0 || r == rows - 1 || c == 0 || c == cols - 1);
                if (isBorder) {
                    queueR[qTail] = r;
                    queueC[qTail] = c;
                    qTail++;
                    visitedCells[r][c] = true;
                }
            }
        }
    }

    if (outsideCount == 0) return false;
    if (qTail == 0 && outsideCount > 0) return false;

    int dr[] = {-1, 1, 0, 0};
    int dc[] = {0, 0, -1, 1};
    int reachedCount = 0;

    while (qHead < qTail) {
        int r = queueR[qHead];
        int c = queueC[qHead];
        qHead++;
        reachedCount++;

        for (int i = 0; i < 4; i++) {
            int nr = r + dr[i];
            int nc = c + dc[i];
            if (nr >= 0 && nr < rows && nc >= 0 && nc < cols) {
                if (cells[nr][nc] == 0 && !visitedCells[nr][nc]) {
                    visitedCells[nr][nc] = true;
                    queueR[qTail] = nr;
                    queueC[qTail] = nc;
                    qTail++;
                }
            }
        }
    }

    return reachedCount == outsideCount;
}

// Check if a cell configuration has any diagonal checkerboard (degree-4 vertices)
static bool hasDiagonalCheckerboard(int8_t cells[MAX_ROWS][MAX_COLS]) {
    for (int r = 0; r < rows - 1; r++) {
        for (int c = 0; c < cols - 1; c++) {
            int tl = cells[r][c];
            int tr = cells[r][c + 1];
            int bl = cells[r + 1][c];
            int br = cells[r + 1][c + 1];
            if (tl == br && tr == bl && tl != tr) {
                return true;
            }
        }
    }
    return false;
}

static inline int vertexCellSum(int vr, int vc) {
    return getCell(vr - 1, vc - 1, genCells) +
           getCell(vr - 1, vc,     genCells) +
           getCell(vr,     vc - 1, genCells) +
           getCell(vr,     vc,     genCells);
}

static inline bool hasLoopEdgeFromVertex(int vr, int vc, int dir) {
    if (dir == 0) return (vr > 0)    && (getCell(vr - 1, vc - 1, genCells) != getCell(vr - 1, vc, genCells));
    if (dir == 1) return (vr < rows) && (getCell(vr,     vc - 1, genCells) != getCell(vr,     vc, genCells));
    if (dir == 2) return (vc > 0)    && (getCell(vr - 1, vc - 1, genCells) != getCell(vr,     vc - 1, genCells));
    return               (vc < cols) && (getCell(vr - 1, vc,     genCells) != getCell(vr,     vc, genCells));
}

static inline int traceToNextCorner(int vr, int vc, int stepDir, int* outCornerS, int* outSegLen, int* outNextR, int* outNextC) {
    static const int dR[4] = {-1, 1, 0, 0};
    static const int dC[4] = {0, 0, -1, 1};
    static const int opp[4] = {1, 0, 3, 2};
    int nr = vr + dR[stepDir];
    int nc = vc + dC[stepDir];
    int segLen = 1;
    while (segLen <= 6) {
        if (nr < 0 || nr > rows || nc < 0 || nc > cols) return -1;
        int s = vertexCellSum(nr, nc);
        if (s == 1 || s == 3) {
            for (int d = 0; d < 4; d++) {
                if (d != opp[stepDir] && hasLoopEdgeFromVertex(nr, nc, d)) {
                    *outCornerS = s;
                    *outSegLen = segLen;
                    *outNextR = nr;
                    *outNextC = nc;
                    return d;
                }
            }
            return -1;
        }
        if (s != 2) return -1;
        nr += dR[stepDir];
        nc += dC[stepDir];
        segLen++;
    }
    return -1;
}

static inline void measureCornerRuns(int vr, int vc, int s, int* outStairLen, int* outAltLen) {
    int dirs[2];
    int dCount = 0;
    for (int d = 0; d < 4; d++) {
        if (hasLoopEdgeFromVertex(vr, vc, d)) {
            if (dCount < 2) dirs[dCount] = d;
            dCount++;
        }
    }
    if (dCount != 2) {
        *outStairLen = 1;
        *outAltLen = 1;
        return;
    }

    int altSide[2] = {0, 0};
    int stairSide[2] = {0, 0};
    for (int side = 0; side < 2; side++) {
        int curR = vr, curC = vc, curDir = dirs[side], curS = s;
        bool stillStair = true;
        for (int step = 0; step < 5; step++) {
            int ns = 0, segLen = 0, nxtR = 0, nxtC = 0;
            int nxtDir = traceToNextCorner(curR, curC, curDir, &ns, &segLen, &nxtR, &nxtC);
            if (nxtDir == -1) break;
            if (ns != (4 - curS)) break;
            altSide[side]++;
            if (stillStair && segLen == 1) stairSide[side]++;
            else stillStair = false;
            curR = nxtR; curC = nxtC; curDir = nxtDir; curS = ns;
        }
    }
    *outStairLen = 1 + stairSide[0] + stairSide[1];
    *outAltLen = 1 + altSide[0] + altSide[1];
}

// Strict O(1) simple-point check preserving single closed loop, no holes, no checkerboard,
// no 4x4 homogeneous block, area bounds, and non-empty sector coverage.
static bool canFlipCell(int r, int c, int insideCount, int minInside, int maxInside,
                        int numSectorsX, int numSectorsY, const int sectorCounts[4][4],
                        const int rimCounts[4]) {
    int cur = genCells[r][c];
    int nxt = cur ^ 1;
    if (cur == 0 && insideCount + 1 > maxInside) return false;
    if (cur == 1 && insideCount - 1 < minInside) return false;

    if (cur == 1) {
        int sy = (r * numSectorsY) / rows;
        int sx = (c * numSectorsX) / cols;
        if (sy >= 0 && sy < numSectorsY && sx >= 0 && sx < numSectorsX) {
            if (sectorCounts[sy][sx] <= 1) return false;
        }
        if (r == 0 && rimCounts[0] <= 1) return false;
        if (r == rows - 1 && rimCounts[1] <= 1) return false;
        if (c == 0 && rimCounts[2] <= 1) return false;
        if (c == cols - 1 && rimCounts[3] <= 1) return false;
    }

    int ring[8] = {
        getCell(r - 1, c,     genCells), // N
        getCell(r - 1, c + 1, genCells), // NE
        getCell(r,     c + 1, genCells), // E
        getCell(r + 1, c + 1, genCells), // SE
        getCell(r + 1, c,     genCells), // S
        getCell(r + 1, c - 1, genCells), // SW
        getCell(r,     c - 1, genCells), // W
        getCell(r - 1, c - 1, genCells)  // NW
    };
    int orthOnes = ring[0] + ring[2] + ring[4] + ring[6];
    if (orthOnes == 0 || orthOnes == 4) return false;

    int trans = 0;
    for (int i = 0; i < 8; i++) {
        if (ring[i] != ring[(i + 1) & 7]) trans++;
    }
    if (trans != 2) return false;

    // Prevent forming any 4x4 homogeneous block (either all 1 or all 0)
    for (int dy = -3; dy <= 0; dy++) {
        for (int dx = -3; dx <= 0; dx++) {
            int brR = r + dy;
            int brC = c + dx;
            if (brR < 0 || brR + 3 >= rows || brC < 0 || brC + 3 >= cols) continue;
            bool blockFull = true;
            for (int i = 0; i < 4; i++) {
                for (int j = 0; j < 4; j++) {
                    if (i == -dy && j == -dx) continue;
                    if (genCells[brR + i][brC + j] != nxt) {
                        blockFull = false;
                        break;
                    }
                }
                if (!blockFull) break;
            }
            if (blockFull) return false;
        }
    }
    return true;
}

static inline int cellEdgeCountFromGen(int r, int c) {
    int st = genCells[r][c];
    int e = 0;
    if (st != getCell(r - 1, c, genCells)) e++;
    if (st != getCell(r + 1, c, genCells)) e++;
    if (st != getCell(r, c - 1, genCells)) e++;
    if (st != getCell(r, c + 1, genCells)) e++;
    return e;
}

// Local aesthetic cost around cell (r, c): penalizes staircases, long 1-wide straight tentacles/canyons,
// large 3x3 blocks, and adjacent 3-clue U-turns.
static double localLoopCost(int r, int c) {
    double cost = 0.0;

    // A. Staircase / alternating bend penalty on nearby vertices
    int vrMin = (r - 2 > 0) ? (r - 2) : 0;
    int vrMax = (r + 3 < rows) ? (r + 3) : rows;
    int vcMin = (c - 2 > 0) ? (c - 2) : 0;
    int vcMax = (c + 3 < cols) ? (c + 3) : cols;
    for (int vr = vrMin; vr <= vrMax; vr++) {
        for (int vc = vcMin; vc <= vcMax; vc++) {
            int s = vertexCellSum(vr, vc);
            if (s == 1 || s == 3) {
                int stairLen = 1, altLen = 1;
                measureCornerRuns(vr, vc, s, &stairLen, &altLen);
                if (stairLen == 5) cost += 25.0;
                else if (stairLen >= 6) cost += (double)(stairLen - 4) * (double)(stairLen - 4) * 50.0;
                if (altLen >= 7) cost += (double)(altLen - 6) * 20.0;
            }
        }
    }

    // B. Thin 1-wide straight corridor penalty (both inside 1 and outside 0)
    int rrMin = (r - 1 > 0) ? (r - 1) : 0;
    int rrMax = (r + 1 < rows) ? (r + 1) : (rows - 1);
    int ccMin = (c - 1 > 0) ? (c - 1) : 0;
    int ccMax = (c + 1 < cols) ? (c + 1) : (cols - 1);

    int cScanMin = (c - 7 > 0) ? (c - 7) : 0;
    int cScanMax = (c + 7 < cols) ? (c + 7) : (cols - 1);
    for (int rr = rrMin; rr <= rrMax; rr++) {
        for (int val = 0; val <= 1; val++) {
            int run = 0;
            for (int cc = cScanMin; cc <= cScanMax; cc++) {
                if (genCells[rr][cc] == val &&
                    getCell(rr - 1, cc, genCells) != val &&
                    getCell(rr + 1, cc, genCells) != val) {
                    run++;
                } else {
                    if (run >= 4) cost += (double)((run - 3) * (run - 3)) * 50.0;
                    run = 0;
                }
            }
            if (run >= 4) cost += (double)((run - 3) * (run - 3)) * 50.0;
        }
    }

    int rScanMin = (r - 7 > 0) ? (r - 7) : 0;
    int rScanMax = (r + 7 < rows) ? (r + 7) : (rows - 1);
    for (int cc = ccMin; cc <= ccMax; cc++) {
        for (int val = 0; val <= 1; val++) {
            int run = 0;
            for (int rr = rScanMin; rr <= rScanMax; rr++) {
                if (genCells[rr][cc] == val &&
                    getCell(rr, cc - 1, genCells) != val &&
                    getCell(rr, cc + 1, genCells) != val) {
                    run++;
                } else {
                    if (run >= 4) cost += (double)((run - 3) * (run - 3)) * 50.0;
                    run = 0;
                }
            }
            if (run >= 4) cost += (double)((run - 3) * (run - 3)) * 50.0;
        }
    }

    // C. Light 3x3 homogeneous block penalty (includes 2-deep border empty strips using exterior = 0)
    for (int dy = -2; dy <= 0; dy++) {
        for (int dx = -2; dx <= 0; dx++) {
            int brR = r + dy, brC = c + dx;
            if (brR < -1 || brR + 2 > rows || brC < -1 || brC + 2 > cols) continue;
            bool isBorderWin = (brR < 0 || brR + 2 >= rows || brC < 0 || brC + 2 >= cols);
            int sum = 0;
            for (int i = 0; i < 3; i++) {
                for (int j = 0; j < 3; j++) sum += getCell(brR + i, brC + j, genCells);
            }
            if (sum == 0) cost += isBorderWin ? 8.0 : 6.0;
            else if (!isBorderWin && sum == 9) cost += 6.0;
        }
    }

    // D. Penalize 3-edge cell clusters (a 3-cell with >= 2 orthogonal neighbor 3-cells)
    int r3Min = (r - 2 > 0) ? (r - 2) : 0;
    int r3Max = (r + 2 < rows) ? (r + 2) : (rows - 1);
    int c3Min = (c - 2 > 0) ? (c - 2) : 0;
    int c3Max = (c + 2 < cols) ? (c + 2) : (cols - 1);
    for (int rr = r3Min; rr <= r3Max; rr++) {
        for (int cc = c3Min; cc <= c3Max; cc++) {
            if (cellEdgeCountFromGen(rr, cc) == 3) {
                int adj3 = 0;
                if (rr > 0 && cellEdgeCountFromGen(rr - 1, cc) == 3) adj3++;
                if (rr + 1 < rows && cellEdgeCountFromGen(rr + 1, cc) == 3) adj3++;
                if (cc > 0 && cellEdgeCountFromGen(rr, cc - 1) == 3) adj3++;
                if (cc + 1 < cols && cellEdgeCountFromGen(rr, cc + 1) == 3) adj3++;
                if (adj3 >= 2) cost += 20.0;
            }
        }
    }

    // E. Penalize long empty runs (>= 6) along the outermost border rows/cols
    if (r == 0 || r == rows - 1) {
        int cMin = (c - 7 > 0) ? (c - 7) : 0;
        int cMax = (c + 7 < cols) ? (c + 7) : (cols - 1);
        int run = 0;
        for (int cc = cMin; cc <= cMax; cc++) {
            if (genCells[r][cc] == 0) {
                run++;
            } else {
                if (run >= 6) cost += (double)((run - 5) * (run - 5)) * 12.0;
                run = 0;
            }
        }
        if (run >= 6) cost += (double)((run - 5) * (run - 5)) * 12.0;
    }
    if (c == 0 || c == cols - 1) {
        int rMin = (r - 7 > 0) ? (r - 7) : 0;
        int rMax = (r + 7 < rows) ? (r + 7) : (rows - 1);
        int run = 0;
        for (int rr = rMin; rr <= rMax; rr++) {
            if (genCells[rr][c] == 0) {
                run++;
            } else {
                if (run >= 6) cost += (double)((run - 5) * (run - 5)) * 12.0;
                run = 0;
            }
        }
        if (run >= 6) cost += (double)((run - 5) * (run - 5)) * 12.0;
    }

    return cost;
}

// Growth Loop Generator (Phase 1: Incremental Frontier Balanced Growth + Phase 2: Topology-Preserving Sculpting)
static void generateRandomLoop() {
    int numSectorsX = cols >= 24 ? 4 : (cols >= 8 ? 3 : 2);
    int numSectorsY = rows >= 12 ? 4 : (rows >= 8 ? 3 : 2);
    int totalCells = rows * cols;

    int attempts = 0;
    int maxAttempts = 40;
    bool success = false;
    double fillRatioMin = 0.45;
    double fillRatioMax = 0.58;
    int dr[] = {-1, 1, 0, 0};
    int dc[] = {0, 0, -1, 1};

    static int frontierR[MAX_CELLS];
    static int frontierC[MAX_CELLS];
    static bool inFrontier[MAX_ROWS][MAX_COLS];
    static Candidate candidates[MAX_CELLS];
    static int candFrontierIdx[MAX_CELLS];
    static uint8_t block3x3Ones[MAX_ROWS + 4][MAX_COLS + 4];
    static uint8_t block4x4Ones[MAX_ROWS][MAX_COLS];

    while (attempts < maxAttempts && !success) {
        attempts++;
        memset(genCells, 0, sizeof(genCells)); // 0 = Outside, 1 = Inside
        memset(inFrontier, 0, sizeof(inFrontier));
        memset(block3x3Ones, 0, sizeof(block3x3Ones));
        memset(block4x4Ones, 0, sizeof(block4x4Ones));

        int sectorCounts[4][4];
        memset(sectorCounts, 0, sizeof(sectorCounts));
        int borderSeg[4][4];
        memset(borderSeg, 0, sizeof(borderSeg));

        // Pick a random start cell
        int startR = rand() % rows;
        int startC = rand() % cols;
        genCells[startR][startC] = 1;
        if (startR == 0) borderSeg[0][(startC * numSectorsX) / cols]++;
        if (startR == rows - 1) borderSeg[1][(startC * numSectorsX) / cols]++;
        if (startC == 0) borderSeg[2][(startR * numSectorsY) / rows]++;
        if (startC == cols - 1) borderSeg[3][(startR * numSectorsY) / rows]++;
        for (int dy = -2; dy <= 0; dy++) {
            for (int dx = -2; dx <= 0; dx++) {
                block3x3Ones[startR + dy + 2][startC + dx + 2]++;
            }
        }
        {
            int r0 = (startR - 3 > 0) ? (startR - 3) : 0;
            int r1 = (startR < rows - 4) ? startR : (rows - 4);
            int c0 = (startC - 3 > 0) ? (startC - 3) : 0;
            int c1 = (startC < cols - 4) ? startC : (cols - 4);
            for (int br = r0; br <= r1; br++) {
                for (int bc = c0; bc <= c1; bc++) {
                    block4x4Ones[br][bc]++;
                }
            }
        }
        {
            int sy = (startR * numSectorsY) / rows;
            int sx = (startC * numSectorsX) / cols;
            if (sy >= 0 && sy < numSectorsY && sx >= 0 && sx < numSectorsX) {
                sectorCounts[sy][sx]++;
            }
        }

        int frontierCount = 0;
        for (int i = 0; i < 4; i++) {
            int nr = startR + dr[i];
            int nc = startC + dc[i];
            if (nr >= 0 && nr < rows && nc >= 0 && nc < cols) {
                inFrontier[nr][nc] = true;
                frontierR[frontierCount] = nr;
                frontierC[frontierCount] = nc;
                frontierCount++;
            }
        }

        fillRatioMin = 0.60;
        fillRatioMax = 0.75;
        if (totalCells <= 36) {
            fillRatioMin = 0.35;
            fillRatioMax = 0.47;
        } else if (totalCells <= 64) {
            fillRatioMin = 0.42;
            fillRatioMax = 0.54;
        } else if (totalCells <= 144) {
            fillRatioMin = 0.46;
            fillRatioMax = 0.58;
        } else if (totalCells >= 400) {
            fillRatioMin = 0.44;
            fillRatioMax = 0.51;
        }

        int targetInsideCount = (int)(totalCells * (fillRatioMin + ((double)rand() / RAND_MAX) * (fillRatioMax - fillRatioMin)));
        int insideCount = 1;

        while (insideCount < targetInsideCount && frontierCount > 0) {
            int candCount = 0;
            double totalScore = 0.0;

            for (int f = 0; f < frontierCount; f++) {
                int r = frontierR[f];
                int c = frontierC[f];
                if (genCells[r][c] != 0) continue;

                // O(1) simple-point check prevents holes, disconnected components, and checkerboards
                int ring[8] = {
                    getCell(r - 1, c,     genCells), // N
                    getCell(r - 1, c + 1, genCells), // NE
                    getCell(r,     c + 1, genCells), // E
                    getCell(r + 1, c + 1, genCells), // SE
                    getCell(r + 1, c,     genCells), // S
                    getCell(r + 1, c - 1, genCells), // SW
                    getCell(r,     c - 1, genCells), // W
                    getCell(r - 1, c - 1, genCells)  // NW
                };
                int orthOnes = ring[0] + ring[2] + ring[4] + ring[6];
                if (orthOnes == 0 || orthOnes == 4) continue;

                int trans = 0;
                for (int i = 0; i < 8; i++) {
                    if (ring[i] != ring[(i + 1) & 7]) trans++;
                }
                if (trans != 2) continue;

                // O(1) Inside 4x4 block restriction (only possible if >= 2 orthogonal inside neighbors)
                if (orthOnes >= 2) {
                    bool wouldForm4x4Inside = false;
                    int r0 = (r - 3 > 0) ? (r - 3) : 0;
                    int r1 = (r < rows - 4) ? r : (rows - 4);
                    int c0 = (c - 3 > 0) ? (c - 3) : 0;
                    int c1 = (c < cols - 4) ? c : (cols - 4);
                    for (int br = r0; br <= r1; br++) {
                        for (int bc = c0; bc <= c1; bc++) {
                            if (block4x4Ones[br][bc] == 15) {
                                wouldForm4x4Inside = true;
                                break;
                            }
                        }
                        if (wouldForm4x4Inside) break;
                    }
                    if (wouldForm4x4Inside) continue;
                }

                double neighborScore = (orthOnes == 1) ? 5.0 : ((orthOnes == 2) ? 4.5 : 1.5);

                double bendMultiplier = 1.0;
                if (orthOnes == 1) {
                    int firstNeighborR = (ring[0]) ? (r - 1) : ((ring[4]) ? (r + 1) : r);
                    int firstNeighborC = (ring[6]) ? (c - 1) : ((ring[2]) ? (c + 1) : c);

                    int chainR[5], chainC[5];
                    chainR[0] = r; chainC[0] = c;
                    chainR[1] = firstNeighborR; chainC[1] = firstNeighborC;
                    int chainLen = 2;
                    int curR = firstNeighborR, curC = firstNeighborC;
                    int prevR = r, prevC = c;
                    while (chainLen < 5) {
                        int nbCount = 0, nextR = -1, nextC = -1;
                        for (int j = 0; j < 4; j++) {
                            int nnr = curR + dr[j];
                            int nnc = curC + dc[j];
                            if (nnr == prevR && nnc == prevC) continue;
                            if (nnr >= 0 && nnr < rows && nnc >= 0 && nnc < cols && genCells[nnr][nnc] == 1) {
                                nbCount++;
                                nextR = nnr; nextC = nnc;
                            }
                        }
                        if (nbCount != 1) break;
                        chainR[chainLen] = nextR;
                        chainC[chainLen] = nextC;
                        chainLen++;
                        prevR = curR; prevC = curC;
                        curR = nextR; curC = nextC;
                    }

                    if (chainLen >= 3) {
                        int dR0 = chainR[1] - chainR[0];
                        int dC0 = chainC[1] - chainC[0];
                        bool isCollinear = (dR0 == (chainR[2] - chainR[1])) && (dC0 == (chainC[2] - chainC[1]));
                        if (isCollinear) {
                            int sLen = 1;
                            for (int k = 2; k + 1 < chainLen; k++) {
                                if ((chainR[k] - chainR[k + 1] == dR0) && (chainC[k] - chainC[k + 1] == dC0)) sLen++;
                                else break;
                            }
                            if (sLen == 1) bendMultiplier = 1.15;
                            else if (sLen == 2) bendMultiplier = 0.75;
                            else bendMultiplier = 0.15;
                        } else {
                            bool isStaircase = false;
                            if (chainLen >= 4) {
                                int step0R = chainR[0] - chainR[1], step0C = chainC[0] - chainC[1];
                                int step2R = chainR[2] - chainR[3], step2C = chainC[2] - chainC[3];
                                if (step0R == step2R && step0C == step2C) isStaircase = true;
                            }
                            bendMultiplier = isStaircase ? 0.35 : 1.05;
                        }
                    }
                }

                double sectorBonus = 1.0;
                int sy = (r * numSectorsY) / rows;
                int sx = (c * numSectorsX) / cols;
                if (sy >= 0 && sy < numSectorsY && sx >= 0 && sx < numSectorsX) {
                    int sc = sectorCounts[sy][sx];
                    sectorBonus = (sc == 0) ? 8.0 : (1.0 + 2.5 / (1.0 + sc));
                }

                int brokenOutsideBlocks = 0;
                for (int dy = -2; dy <= 0; dy++) {
                    for (int dx = -2; dx <= 0; dx++) {
                        if (block3x3Ones[r + dy + 2][c + dx + 2] == 0) {
                            brokenOutsideBlocks++;
                        }
                    }
                }

                double borderBonus = 1.0;
                if (r == 0 && borderSeg[0][(c * numSectorsX) / cols] == 0) borderBonus *= 1.6;
                if (r == rows - 1 && borderSeg[1][(c * numSectorsX) / cols] == 0) borderBonus *= 1.6;
                if (c == 0 && borderSeg[2][(r * numSectorsY) / rows] == 0) borderBonus *= 1.6;
                if (c == cols - 1 && borderSeg[3][(r * numSectorsY) / rows] == 0) borderBonus *= 1.6;
                if (borderBonus > 2.0) borderBonus = 2.0;

                double breakerBonus = 1.0 + 1.0 * brokenOutsideBlocks;
                double score = neighborScore * bendMultiplier * sectorBonus * breakerBonus * borderBonus;

                candidates[candCount].r = r;
                candidates[candCount].c = c;
                candidates[candCount].score = score;
                candFrontierIdx[candCount] = f;
                totalScore += score;
                candCount++;
            }

            if (candCount == 0) break;

            // Weighted random selection (roulette wheel) across valid frontier candidates
            int chosenIdx = candCount - 1;
            if (totalScore > 0.0) {
                double pick = ((double)rand() / ((double)RAND_MAX + 1.0)) * totalScore;
                double acc = 0.0;
                for (int i = 0; i < candCount; i++) {
                    acc += candidates[i].score;
                    if (pick <= acc) {
                        chosenIdx = i;
                        break;
                    }
                }
            } else {
                chosenIdx = rand() % candCount;
            }

            int cr = candidates[chosenIdx].r;
            int cc = candidates[chosenIdx].c;
            int chosenFIdx = candFrontierIdx[chosenIdx];

            // Remove chosen cell from frontier in O(1)
            frontierCount--;
            frontierR[chosenFIdx] = frontierR[frontierCount];
            frontierC[chosenFIdx] = frontierC[frontierCount];

            genCells[cr][cc] = 1;
            insideCount++;
            if (cr == 0) borderSeg[0][(cc * numSectorsX) / cols]++;
            if (cr == rows - 1) borderSeg[1][(cc * numSectorsX) / cols]++;
            if (cc == 0) borderSeg[2][(cr * numSectorsY) / rows]++;
            if (cc == cols - 1) borderSeg[3][(cr * numSectorsY) / rows]++;
            for (int dy = -2; dy <= 0; dy++) {
                for (int dx = -2; dx <= 0; dx++) {
                    block3x3Ones[cr + dy + 2][cc + dx + 2]++;
                }
            }
            {
                int r0 = (cr - 3 > 0) ? (cr - 3) : 0;
                int r1 = (cr < rows - 4) ? cr : (rows - 4);
                int c0 = (cc - 3 > 0) ? (cc - 3) : 0;
                int c1 = (cc < cols - 4) ? cc : (cols - 4);
                for (int br = r0; br <= r1; br++) {
                    for (int bc = c0; bc <= c1; bc++) {
                        block4x4Ones[br][bc]++;
                    }
                }
            }
            {
                int sy = (cr * numSectorsY) / rows;
                int sx = (cc * numSectorsX) / cols;
                if (sy >= 0 && sy < numSectorsY && sx >= 0 && sx < numSectorsX) {
                    sectorCounts[sy][sx]++;
                }
            }

            // Add newly exposed outside neighbors to frontier
            for (int i = 0; i < 4; i++) {
                int nr = cr + dr[i];
                int nc = cc + dc[i];
                if (nr >= 0 && nr < rows && nc >= 0 && nc < cols && genCells[nr][nc] == 0 && !inFrontier[nr][nc]) {
                    inFrontier[nr][nc] = true;
                    frontierR[frontierCount] = nr;
                    frontierC[frontierCount] = nc;
                    frontierCount++;
                }
            }
        }

        bool borderBandsOk = true;
        if (rows >= 5 && cols >= 5) {
            int sTop = 0, sBot = 0, sLeft = 0, sRight = 0;
            for (int sx = 0; sx < numSectorsX; sx++) {
                sTop += borderSeg[0][sx];
                sBot += borderSeg[1][sx];
            }
            for (int sy = 0; sy < numSectorsY; sy++) {
                sLeft += borderSeg[2][sy];
                sRight += borderSeg[3][sy];
            }
            if (sTop == 0 || sBot == 0 || sLeft == 0 || sRight == 0) borderBandsOk = false;
        }

        int minAcceptableInsideCount = (int)(targetInsideCount * 0.9);
        if (insideCount >= minAcceptableInsideCount && 
            borderBandsOk &&
            checkSectorCoverage(genCells, numSectorsX, numSectorsY) && 
            !hasDiagonalCheckerboard(genCells)) {
            success = true;
        }
    }

    // Phase 2: Topology-preserving bidirectional boundary sculpting (0 <-> 1)
    if (success) {
        int insideCount = 0;
        int sectorCounts[4][4];
        memset(sectorCounts, 0, sizeof(sectorCounts));
        int rimCounts[4] = {0, 0, 0, 0};
        for (int r = 0; r < rows; r++) {
            for (int c = 0; c < cols; c++) {
                if (genCells[r][c] == 1) {
                    insideCount++;
                    int sy = (r * numSectorsY) / rows;
                    int sx = (c * numSectorsX) / cols;
                    if (sy >= 0 && sy < numSectorsY && sx >= 0 && sx < numSectorsX) {
                        sectorCounts[sy][sx]++;
                    }
                    if (r == 0) rimCounts[0]++;
                    if (r == rows - 1) rimCounts[1]++;
                    if (c == 0) rimCounts[2]++;
                    if (c == cols - 1) rimCounts[3]++;
                }
            }
        }

        int minInside = (int)(totalCells * (fillRatioMin - 0.03));
        if (minInside < 4) minInside = 4;
        if (minInside > insideCount) minInside = insideCount;
        int maxInside = (int)(totalCells * (fillRatioMax + 0.06));
        if (maxInside > totalCells - 4) maxInside = totalCells - 4;
        if (maxInside < insideCount) maxInside = insideCount;

        static int cellOrder[MAX_CELLS];
        for (int i = 0; i < totalCells; i++) cellOrder[i] = i;

        int numPasses = 8;
        for (int pass = 0; pass < numPasses; pass++) {
            for (int i = totalCells - 1; i > 0; i--) {
                int j = rand() % (i + 1);
                int tmp = cellOrder[i];
                cellOrder[i] = cellOrder[j];
                cellOrder[j] = tmp;
            }

            int flipsThisPass = 0;
            for (int k = 0; k < totalCells; k++) {
                int idx = cellOrder[k];
                int r = idx / cols;
                int c = idx % cols;

                if (!canFlipCell(r, c, insideCount, minInside, maxInside, numSectorsX, numSectorsY, sectorCounts, rimCounts)) {
                    continue;
                }

                double before = localLoopCost(r, c);
                int oldVal = genCells[r][c];
                genCells[r][c] = oldVal ^ 1;
                double after = localLoopCost(r, c);
                double delta = after - before;

                if (delta < -1e-6) {
                    flipsThisPass++;
                    int sy = (r * numSectorsY) / rows;
                    int sx = (c * numSectorsX) / cols;
                    if (oldVal == 0) {
                        insideCount++;
                        if (sy >= 0 && sy < numSectorsY && sx >= 0 && sx < numSectorsX) sectorCounts[sy][sx]++;
                        if (r == 0) rimCounts[0]++;
                        if (r == rows - 1) rimCounts[1]++;
                        if (c == 0) rimCounts[2]++;
                        if (c == cols - 1) rimCounts[3]++;
                    } else {
                        insideCount--;
                        if (sy >= 0 && sy < numSectorsY && sx >= 0 && sx < numSectorsX) sectorCounts[sy][sx]--;
                        if (r == 0) rimCounts[0]--;
                        if (r == rows - 1) rimCounts[1]--;
                        if (c == 0) rimCounts[2]--;
                        if (c == cols - 1) rimCounts[3]--;
                    }
                } else {
                    genCells[r][c] = oldVal;
                }
            }
            if (flipsThisPass == 0) break;
        }
    }

    // Convert cell Inside/Outside representation to Loop Edges
    memset(edgeStates, -1, sizeof(edgeStates));
    for (int r = 0; r <= rows; r++) {
        for (int c = 0; c < cols; c++) {
            int topCell = getCell(r - 1, c, genCells);
            int bottomCell = getCell(r, c, genCells);
            if (topCell != bottomCell) {
                edgeStates[r * cols + c] = 1;
            }
        }
    }
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c <= cols; c++) {
            int leftCell = getCell(r, c - 1, genCells);
            int rightCell = getCell(r, c, genCells);
            int idx = numH + r * (cols + 1) + c;
            if (leftCell != rightCell) {
                edgeStates[idx] = 1;
            }
        }
    }
}

// Calculate clues based on loop edge transitions
static void calculateClues() {
    memset(clues, -1, sizeof(clues));
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            int state = genCells[r][c];
            int edgeCount = 0;

            if (state != getCell(r - 1, c, genCells)) edgeCount++;
            if (state != getCell(r + 1, c, genCells)) edgeCount++;
            if (state != getCell(r, c - 1, genCells)) edgeCount++;
            if (state != getCell(r, c + 1, genCells)) edgeCount++;

            clues[r * cols + c] = edgeCount;
        }
    }
}

static int debugTimeoutCount = 0;
static int debugContradictionCount = 0;
static int solvabilityChecks = 0;
static int fastPathCount = 0;

// Fast solver validation for minimization
static bool checkSolvability(const char* difficulty) {
    solvabilityChecks++;
    
    // Backup current edgeStates before solving
    static int8_t origEdges[MAX_EDGES];
    memcpy(origEdges, edgeStates, numEdges);
    
    memset(edgeStates, 0, numEdges);
    
    int result = 0;
    
    // For Easy mode, disable all global rules to ensure it can be solved purely by local patterns
    set_solver_difficulty(difficulty);

    if (strcmp(difficulty, "Easy") == 0 || strcmp(difficulty, "easy") == 0) {
        // Easy mode: strict 0-step lookahead (pure deduction)
        bool deductSuccess = deduct();
        bool solvedSuccess = isSolved();
        bool allDecided = true;
        for (int i = 0; i < numEdges; i++) {
            if (edgeStates[i] == 0) {
                allDecided = false;
                break;
            }
        }
        
        if (deductSuccess && solvedSuccess && allDecided) {
            last_solved_max_difficulty = 1;
            result = 1;
        } else {
            result = 0;
        }
    } else {
        // Human solvability check
        set_solver_difficulty(difficulty);
        result = check_human_solvability();
        lookaheadMaxLimit = 0; // Reset limit
    }
    
    memcpy(edgeStates, origEdges, numEdges); // restore original
    
    if (result == 1) {
        fastPathCount++;
    } else if (result == 0) {
        debugContradictionCount++;
    } else if (result == -2) {
        debugContradictionCount++; // treat stalled as not solvable
    } else if (result == -3) {
        // Solvable but poor tokiaji (consecutive hard techniques) - treat as not solvable
    }
    
    return (result == 1);
}

// 判定用関数：Epic Criteria（高度なアルゴリズムが使われたか）
static bool checkEpicCriteria(const char* difficulty) {
    static int8_t backupEdges[MAX_EDGES];
    memcpy(backupEdges, edgeStates, numEdges);
    memset(edgeStates, 0, numEdges);

    reset_ac3_rule_times();
    
    // Check solvability with the specific difficulty setting
    bool solvable = checkSolvability(difficulty);
    
    bool usedGF2 = (ac3_rule_hit_counts[151] > 0); // 151: GF2
    bool usedJordan = (ac3_rule_hit_counts[142] > 0); // 142: Jordan Curve
    bool usedNoEarlyClose = (ac3_rule_hit_counts[141] > 0); // 141: ループの早期閉路禁止
    bool usedBridge = (ac3_rule_hit_counts[152] > 0); // 152: 全体連結性(Bridge)
    
    // 全ての高度な大域定理が「新しいエッジを確定させた」場合にのみOKとする（真の全部乗せ）
    bool meetsCriteria = (usedGF2 && usedJordan && usedNoEarlyClose && usedBridge);
    
    memcpy(edgeStates, backupEdges, numEdges);
    return meetsCriteria && solvable;
}

static inline bool hasAdjZeroCell(int r, int c) {
    for (int dr = -1; dr <= 1; dr++) {
        for (int dc = -1; dc <= 1; dc++) {
            if (dr == 0 && dc == 0) continue;
            int nr = r + dr;
            int nc = c + dc;
            if (nr >= 0 && nr < rows && nc >= 0 && nc < cols && clues[nr * cols + nc] == 0) {
                return true;
            }
        }
    }
    return false;
}

// Solvability-checked batched symmetric elimination of adjacent '0' clues
static void eliminateAdjacentZerosSymmetricallyChecked(const char* difficulty) {
    static bool zeroLocked[MAX_CELLS];
    static int zeroCands[MAX_CELLS];
    int totalCells = rows * cols;
    memset(zeroLocked, 0, totalCells * sizeof(bool));

    int batchSize = 8;
    int consecutiveOk = 0;

    while (true) {
        int candCount = 0;
        for (int r = 0; r < rows; r++) {
            for (int c = 0; c < cols; c++) {
                int idx = r * cols + c;
                if (clues[idx] == 0 && !zeroLocked[idx] && hasAdjZeroCell(r, c)) {
                    zeroCands[candCount++] = idx;
                }
            }
        }
        if (candCount == 0) break;

        for (int i = candCount - 1; i > 0; i--) {
            int j = rand() % (i + 1);
            int tmp = zeroCands[i];
            zeroCands[i] = zeroCands[j];
            zeroCands[j] = tmp;
        }

        int savedA[16], savedB[16];
        int8_t savedValA[16], savedValB[16];
        int actualBatch = 0;

        for (int k = 0; k < candCount && actualBatch < batchSize; k++) {
            int cellA = zeroCands[k];
            int r = cellA / cols;
            int c = cellA % cols;
            if (clues[cellA] != 0 || !hasAdjZeroCell(r, c)) continue;

            int symR = rows - 1 - r;
            int symC = cols - 1 - c;
            int cellB = symR * cols + symC;

            savedA[actualBatch] = cellA;
            savedB[actualBatch] = cellB;
            savedValA[actualBatch] = clues[cellA];
            savedValB[actualBatch] = clues[cellB];
            clues[cellA] = -1;
            clues[cellB] = -1;
            actualBatch++;
        }

        if (actualBatch == 0) break;

        if (checkSolvability(difficulty)) {
            consecutiveOk++;
            if (consecutiveOk >= 2 && batchSize < 16) {
                batchSize *= 2;
                consecutiveOk = 0;
            }
        } else {
            for (int b = actualBatch - 1; b >= 0; b--) {
                clues[savedA[b]] = savedValA[b];
                clues[savedB[b]] = savedValB[b];
            }
            consecutiveOk = 0;
            if (batchSize > 1) {
                batchSize /= 2;
            } else {
                zeroLocked[savedA[0]] = true;
            }
        }
    }
}

// FULL MINIMIZATION ENGINE IN C (TOP-DOWN & SYMMETRIC)
static void generate_puzzle_wasm_internal(const char* difficulty) {
    debugTimeoutCount = 0;
    debugContradictionCount = 0;
    lookaheadEdgeTests = 0;
    lookaheadForcedEdgesTotal = 0;
    staticRuleEdgesTotal = 0;
    lutEdgesTotal = 0;
    
    int totalCells = rows * cols;
    static int8_t targetEdgeStates[MAX_EDGES];
    int pairCount = 0;
    
    printf("[C Debug] Starting generate_puzzle_wasm. diff=%s, rows=%d, cols=%d\n", difficulty, rows, cols);
    set_solver_difficulty(difficulty);

    // 1. Generate a random solved loop and calculate target clues until initial board is solvable
    bool outerDone = false;
    int generateAttempts = 0;
    while (!outerDone && generateAttempts < 200) {
        bool initSolvable = false;
        while (!initSolvable && generateAttempts < 200) {
            generateAttempts++;
        clock_t t0 = clock();
#ifdef __EMSCRIPTEN__
        EM_ASM({
            if (typeof self !== 'undefined' && typeof self.reportProgress === 'function') {
                self.reportProgress($0, -1);
            }
        }, generateAttempts);
#endif
        clock_t tProgress = clock();
        generateRandomLoop();
        clock_t tLoop = clock();
        calculateClues();
        clock_t tClues = clock();
        
        // Calculate penalties
        double p3 = calculateConsecutive3Penalty();
        double pZig = calculateZigzagBendPenalty();
        clock_t tPenalties = clock();
        
        // If penalties are too high, we reject this loop to ensure aesthetic quality
        if (p3 > 0.0 || pZig > 0.0) {
            int totalCells = rows * cols;
            double baseAllowed = (totalCells > 150) ? (totalCells - 150) * 80.0 : 0.0;
            double allowedPenalty = (generateAttempts < 5) ? baseAllowed : baseAllowed + (generateAttempts - 5) * 500.0;
            
            if (p3 + pZig > allowedPenalty) {
                printf("[C Debug] Attempt %d: Rejected by penalties. p3=%.1f, pZig=%.1f, allowed=%.1f | loopTime=%.1fms\n",
                       generateAttempts, p3, pZig, allowedPenalty, (double)(tLoop - tProgress) * 1000.0 / CLOCKS_PER_SEC);
                continue; // Reject loop
            }
        }
        
        initSolvable = checkSolvability(difficulty);
        clock_t tSolvable = clock();
        
        printf("[C Debug] Attempt %d: progress=%.1fms, loop=%.1fms, clues=%.1fms, penalties=%.1fms, solvable=%.1fms (solvable=%d)\n",
               generateAttempts,
               (double)(tProgress - t0) * 1000.0 / CLOCKS_PER_SEC,
               (double)(tLoop - tProgress) * 1000.0 / CLOCKS_PER_SEC,
               (double)(tClues - tLoop) * 1000.0 / CLOCKS_PER_SEC,
               (double)(tPenalties - tClues) * 1000.0 / CLOCKS_PER_SEC,
               (double)(tSolvable - tPenalties) * 1000.0 / CLOCKS_PER_SEC,
               initSolvable);
    }

    if (initSolvable) {
        eliminateAdjacentZerosSymmetricallyChecked(difficulty);
    }

    // Store target loop and clues
    memcpy(targetEdgeStates, edgeStates, numEdges);
    memcpy(dbgTargetEdges, edgeStates, numEdges);
    hasDbgTarget = true;

    // Determine target remaining clues based on difficulty
    double keepRatio = 0.0;
    if (strcmp(difficulty, "Easy") == 0 || strcmp(difficulty, "easy") == 0) keepRatio = 0.65;
    else if (strcmp(difficulty, "Medium") == 0 || strcmp(difficulty, "medium") == 0) keepRatio = 0.58;
    else keepRatio = 0.0; // Hard and Master will minimize to the limit

    int targetKeepCount = (int)(totalCells * keepRatio);
    
    // Group cells into 180-degree rotationally symmetric pairs
    typedef struct {
        int cellA;
        int cellB;
        int priority;
    } CellPair;
    
    static CellPair pairs[MAX_CELLS];
    pairCount = 0;
    static bool paired[MAX_CELLS];
    memset(paired, 0, sizeof(paired));
    
    for (int i = 0; i < totalCells; i++) {
        if (paired[i]) continue;
        int r = i / cols;
        int c = i % cols;
        int symIdx = (rows - 1 - r) * cols + (cols - 1 - c);
        
        pairs[pairCount].cellA = i;
        pairs[pairCount].cellB = symIdx;
        paired[i] = true;
        paired[symIdx] = true;
        
        // Calculate priority
        int valA = clues[i];
        int valB = clues[symIdx];
        
        if (strcmp(difficulty, "Master") == 0 || strcmp(difficulty, "Hard") == 0 || strcmp(difficulty, "Pure") == 0 || strcmp(difficulty, "pure") == 0) {
            pairs[pairCount].priority = 0; // Pure random, no bias by default
        } else {
            if (valA == 3 || valB == 3) {
                pairs[pairCount].priority = 2; // Keep 3 (check last)
            } else if (valA == 0 || valB == 0) {
                pairs[pairCount].priority = 2; // Keep 0 (check last)
            } else {
                pairs[pairCount].priority = 0; // Hide 1 and 2 first
            }
        }
        pairCount++;
    }
    
    // Shuffle pairs first
    for (int i = pairCount - 1; i > 0; i--) {
        int j = rand() % (i + 1);
        CellPair temp = pairs[i];
        pairs[i] = pairs[j];
        pairs[j] = temp;
    }
    
    // Sort pairs by priority ascending (0, then 1, then 2)
    for (int i = 0; i < pairCount - 1; i++) {
        for (int j = i + 1; j < pairCount; j++) {
            if (pairs[j].priority < pairs[i].priority) {
                CellPair temp = pairs[i];
                pairs[i] = pairs[j];
                pairs[j] = temp;
            }
        }
    }

    int currentClueCount = 0;
    for (int i = 0; i < totalCells; i++) {
        if (clues[i] != -1) currentClueCount++;
    }

    fastPathCount = 0;
    solvabilityChecks = 0;
    lookaheadEdgeTests = 0;
    staticRuleEdgesTotal = 0;
    lutEdgesTotal = 0;
    
    printf("[C Generator] Starting symmetric minimization. Total cells: %d, Initial clues: %d, Target: %d\n", 
           totalCells, currentClueCount, targetKeepCount);
    
    // Check initial board solvability before any clue removal
    initSolvable = checkSolvability(difficulty);
    printf("Initial Board Solvability check: %d\n", initSolvable);


    // Pass 2: General removal (Batched) with mid-pass checkpoint for fast symmetric rewind
    int minReqDiff = get_min_required_difficulty(difficulty);
    bool isEasy = (strcmp(difficulty, "Easy") == 0 || strcmp(difficulty, "easy") == 0);
    static int8_t checkpointClues[MAX_CELLS];
    int checkpointClueCount = currentClueCount;
    int checkpointPairIdx = 0;
    bool hasCheckpoint = false;
    int rewindCount = 0;
    int maxRewinds = (!isEasy && minReqDiff >= DIFF_EXTREME) ? 3 : 0;

    int batchSize = 16;
    int consecutiveBatchSuccess = 0;
    int i = 0;
    while (true) {
        while (i < pairCount && currentClueCount > targetKeepCount) {
            if (!hasCheckpoint && maxRewinds > 0 && i >= (pairCount * 35) / 100) {
                memcpy(checkpointClues, clues, totalCells);
                checkpointClueCount = currentClueCount;
                checkpointPairIdx = i;
                hasCheckpoint = true;
            }

            int actualBatch = 0;
            int savedCluesA[24];
            int savedCluesB[24];
            int savedIndices[24];
            int batchRemovedClues = 0;

            int b = 0;
            for (; b < batchSize && i + b < pairCount && currentClueCount - batchRemovedClues > targetKeepCount; b++) {
                int idx = i + b;
                int cellA = pairs[idx].cellA;
                if (cellA == -1) continue; // Skip if removed in Pass 1
                int cellB = pairs[idx].cellB;
                
                int8_t valA = clues[cellA];
                int8_t valB = clues[cellB];
                
                if (valA == -1 && valB == -1) continue;

                if (isEasy && (valA == 3 || valB == 3) && ((double)rand() / RAND_MAX) < 0.8) {
                    continue;
                }

                savedCluesA[actualBatch] = valA;
                savedCluesB[actualBatch] = valB;
                savedIndices[actualBatch] = idx;
                actualBatch++;
                
                clues[cellA] = -1;
                clues[cellB] = -1;
                batchRemovedClues += (cellA == cellB) ? 1 : 2;
            }

            if (actualBatch == 0) {
                i += (b == 0) ? 1 : b;
                continue;
            }

            currentClueCount -= batchRemovedClues;

            bool batchSolvable = checkSolvability(difficulty);

            if (batchSolvable) {
                // Batch removal successful
                i += b;
                consecutiveBatchSuccess++;
                if (consecutiveBatchSuccess >= 2 && batchSize < 4 && i < (pairCount * 55) / 100) {
                    batchSize *= 2;
                    consecutiveBatchSuccess = 0;
                }
            } else {
                // Batch failed! Rollback
                consecutiveBatchSuccess = 0;
                for (int k = 0; k < actualBatch; k++) {
                    int idx = savedIndices[k];
                    int cellA = pairs[idx].cellA;
                    int cellB = pairs[idx].cellB;
                    clues[cellA] = savedCluesA[k];
                    clues[cellB] = savedCluesB[k];
                }
                currentClueCount += batchRemovedClues;
                
                if (batchSize > 1) {
                    batchSize /= 2; // Progressively halve the batch size
                } else {
                    // If batchSize is already 1, we just tried removing 1 pair and it failed. Skip this pair.
                    i++;
                }
            }

            if ((i) % 10 == 0 || batchSize > 1) {
                printf("[C Generator] Progress: Checked %d/%d pairs | Clues remaining: %d | FastPath: %d | Timeouts: %d | BatchSize: %d | LookaheadTests: %d\n",
                       i, pairCount, currentClueCount, fastPathCount, debugTimeoutCount, batchSize, lookaheadEdgeTests);
#ifdef __EMSCRIPTEN__
                EM_ASM({
                    if (typeof self !== 'undefined' && typeof self.reportProgress === 'function') {
                        self.reportProgress($0, $1);
                    }
                }, i, pairCount);
#endif
            }
        }

        checkSolvability(difficulty);
        if (last_solved_max_difficulty < minReqDiff && hasCheckpoint && rewindCount < maxRewinds) {
            rewindCount++;
            printf("[C Generator] Reached Max Diff %d < %d after Pass 2. Rewinding to mid-Pass-2 checkpoint (rewind %d/%d)...\n",
                   last_solved_max_difficulty, minReqDiff, rewindCount, maxRewinds);
            memcpy(clues, checkpointClues, totalCells);
            currentClueCount = checkpointClueCount;
            i = checkpointPairIdx;
            batchSize = 2;
            consecutiveBatchSuccess = 0;
            // Re-shuffle remaining pairs from checkpointPairIdx to pairCount - 1
            for (int k = pairCount - 1; k > checkpointPairIdx; k--) {
                int j = checkpointPairIdx + (rand() % (k - checkpointPairIdx + 1));
                CellPair temp = pairs[k];
                pairs[k] = pairs[j];
                pairs[j] = temp;
            }
            continue;
        }
        break;
    }

    printf("[C Generator] Finished symmetric minimization! Final clues remaining: %d/%d (%d%%) | FastPath: %d/%d checks | LookaheadTests: %d | ForcedEdges: %d | StaticEdges: %d | LUTEdges: %d\n", 
           currentClueCount, totalCells, (currentClueCount * 100) / totalCells, fastPathCount, solvabilityChecks, lookaheadEdgeTests, lookaheadForcedEdgesTotal, staticRuleEdgesTotal, lutEdgesTotal);

    // Pass 3: Asymmetric Single Clue Removal (Only when min required difficulty is not yet reached in Pass 2)
    printf("[C Generator] Difficulty Check after Pass 2: Reached Max Diff = %d, Required Min Diff = %d\n", last_solved_max_difficulty, minReqDiff);

    if (!isEasy && last_solved_max_difficulty < minReqDiff) {
        printf("[C Generator] Starting Asymmetric Single Clue Removal Pass 3 for %s (target min diff: %d)...\n", difficulty, minReqDiff);
        
        int singleClues[MAX_CELLS];
        int singleCount = 0;
        for (int idx = 0; idx < totalCells; idx++) {
            if (clues[idx] != -1) {
                singleClues[singleCount++] = idx;
            }
        }
        
        // Shuffle single clues
        for (int idx = singleCount - 1; idx > 0; idx--) {
            int jdx = rand() % (idx + 1);
            int temp = singleClues[idx];
            singleClues[idx] = singleClues[jdx];
            singleClues[jdx] = temp;
        }
        
        int consecutiveFailures = 0;
        int maxConsecutiveFailures = (totalCells > 400) ? 15 : 25;

        for (int idx = 0; idx < singleCount; idx++) {
            int cell = singleClues[idx];
            int8_t savedClue = clues[cell];
            if (savedClue == -1) continue;
            
            clues[cell] = -1;
            
            bool singleSolvable = checkSolvability(difficulty);
            
            if (singleSolvable) {
                currentClueCount--;
                consecutiveFailures = 0;
                printf("[C Generator] Pass 3 removal successful! Clues remaining: %d | Reached Diff: %d\n", currentClueCount, last_solved_max_difficulty);
                if (last_solved_max_difficulty >= minReqDiff) {
                    printf("[C Generator] Target difficulty %d reached in Pass 3! Stopping asymmetric removal early.\n", last_solved_max_difficulty);
                    break;
                }
            } else {
                clues[cell] = savedClue; // Rollback
                consecutiveFailures++;
                if (consecutiveFailures >= maxConsecutiveFailures) {
                    printf("[C Generator] Early stopping Pass 3 after %d consecutive failed removal attempts.\n", consecutiveFailures);
                    break;
                }
            }
        }
        checkSolvability(difficulty);
        printf("[C Generator] Finished asymmetric minimization! Final clues remaining: %d/%d | Final Max Diff Reached: %d / Min Required: %d\n",
               currentClueCount, totalCells, last_solved_max_difficulty, minReqDiff);
    }

    if (last_solved_max_difficulty < minReqDiff && generateAttempts < 50) {
        printf("[C Generator] Attempt %d failed minimum difficulty condition (%d < %d). Retrying with a new loop...\n",
               generateAttempts, last_solved_max_difficulty, minReqDiff);
        continue;
    }
    outerDone = true;
    }

#ifdef __EMSCRIPTEN__
    EM_ASM({
        if (typeof self !== 'undefined' && typeof self.reportProgress === 'function') {
            self.reportProgress($0, $1);
        }
    }, pairCount, pairCount);
#endif

    // Debug symmetry check
    int asymmetryCount = 0;
    for (int i = 0; i < totalCells; i++) {
        int r = i / cols;
        int c = i % cols;
        int symIdx = (rows - 1 - r) * cols + (cols - 1 - c);
        
        bool hasA = (clues[i] != -1);
        bool hasB = (clues[symIdx] != -1);
        if (hasA != hasB) {
            asymmetryCount++;
            printf("[C Debug] Asymmetry detected at cell %d (%d,%d) vs %d (%d,%d) | clues: %d vs %d\n",
                   i, r, c, symIdx, rows - 1 - r, cols - 1 - c, clues[i], clues[symIdx]);
        }
    }
    if (asymmetryCount > 0) {
        printf("[C Debug] TOTAL ASYMMETRIC CELLS: %d / %d\n", asymmetryCount, totalCells);
    } else {
        printf("[C Debug] Perfect 180-degree symmetry confirmed!\n");
    }

    // Finalize: Restore the original target solved loop into edgeStates
    memcpy(edgeStates, targetEdgeStates, numEdges);
    memset(genCells, 0, sizeof(genCells));
}

EMSCRIPTEN_KEEPALIVE
void generate_puzzle_wasm(const char* difficulty) {
    generate_puzzle_wasm_internal(difficulty);
}

EMSCRIPTEN_KEEPALIVE
int get_lookahead_count() {
    return lookaheadEdgeTests;
}

// --- Deduction Logging API ---
EMSCRIPTEN_KEEPALIVE
int get_deduction_log_count() {
    return deduction_log_count;
}

EMSCRIPTEN_KEEPALIVE
DeductionLog* get_deduction_logs_ptr() {
    return deduction_logs;
}

EMSCRIPTEN_KEEPALIVE
int analyze_puzzle(const char* difficulty) {
    memset(edgeStates, 0, numEdges);
    deduction_log_count = 0;
    enable_deduction_logging = true;
    
    if (difficulty && (strcmp(difficulty, "Pure") == 0 || strcmp(difficulty, "pure") == 0)) {
        set_solver_difficulty("Pure");
        ac3_current_difficulty_limit = 1;
    } else {
        restrictLogicToLocal = false;
        enableGF2 = true;
        enableSimLookahead = true;
        enforceTokiaji = false;
        solver_cp_max_hop_cap = 255;
        solver_eq_adjacent_only = false;
        ac3_current_difficulty_limit = DIFF_LOOKAHEAD;
        solver_max_difficulty = DIFF_LOOKAHEAD;
        lookaheadMaxLimit = 100;
        simLookaheadMaxLimit = 0; // Unlimited for Analysis mode
    }
    
    debug_compare_solved = false;
    dsuInitFromCurrent();
    clearStacks();
    
    int result = check_human_solvability();
    
    debug_compare_solved = false;
    enable_deduction_logging = false;
    return result;
}
